"""A pseudo-terminal harness for driving the real TUI in tests (Windows ConPTY through ctypes).

``PtySession`` starts a program attached to a pseudo console, feeds it keys and keeps a small virtual
screen (``VtScreen``) up to date from the escape sequences it prints, so tests can assert on what a user
would see ("Help" popup open, "SHF:ON" shown, "Terminal too small ...") instead of on raw bytes.

Only the Windows implementation exists: a POSIX ``pty`` back end has not been written (and could not be
run where this harness was developed). On other systems ``PTY_AVAILABLE`` is false and the tests skip.
"""

from __future__ import annotations

import codecs
import contextlib
import sys
import threading
import time
import unicodedata
from collections.abc import Callable, Mapping, Sequence
from pathlib import Path

PTY_AVAILABLE = sys.platform == "win32"

# Keys as a terminal sends them.
KEY_UP = b"\x1b[A"
KEY_DOWN = b"\x1b[B"
KEY_RIGHT = b"\x1b[C"
KEY_LEFT = b"\x1b[D"
KEY_PGUP = b"\x1b[5~"
KEY_PGDN = b"\x1b[6~"
KEY_F1 = b"\x1bOP"
KEY_ESC = b"\x1b"
KEY_TAB = b"\t"
KEY_ENTER = b"\r"
KEY_CTRL_C = b"\x03"


# ------------------------------------------------------------------ virtual screen


class VtScreen:
    """Just enough of a VT100 to follow ``spotic``'s output (and ConPTY's own re-rendering)."""

    def __init__(self, cols: int, rows: int) -> None:
        self.cols = cols
        self.rows = rows
        self.cells = [[" "] * cols for _ in range(rows)]
        self.x = 0
        self.y = 0
        self.alt_screen_entered = False
        self.alt_screen_left = False
        self.cursor_hidden = False
        self._state = "text"
        self._params = ""
        self._decoder = codecs.getincrementaldecoder("utf-8")(errors="replace")

    def resize(self, cols: int, rows: int) -> None:
        grid = [[" "] * cols for _ in range(rows)]
        for y in range(min(rows, self.rows)):
            for x in range(min(cols, self.cols)):
                grid[y][x] = self.cells[y][x]
        self.cols, self.rows, self.cells = cols, rows, grid
        self.x = min(self.x, cols - 1)
        self.y = min(self.y, rows - 1)

    def lines(self) -> list[str]:
        return ["".join(row).rstrip() for row in self.cells]

    def text(self) -> str:
        return "\n".join(self.lines())

    def feed(self, data: bytes) -> None:
        for char in self._decoder.decode(data):
            self._char(char)

    # ----------------------------------------------------------------- internals

    def _put(self, char: str) -> None:
        width = 2 if unicodedata.east_asian_width(char) in {"W", "F"} else 1
        if self.x + width > self.cols:
            self.x = 0
            self._line_feed()
        self.cells[self.y][self.x] = char
        if width == 2 and self.x + 1 < self.cols:
            self.cells[self.y][self.x + 1] = ""
        self.x += width
        if self.x >= self.cols:
            self.x = self.cols  # pending wrap, resolved by the next printable

    def _line_feed(self) -> None:
        if self.y + 1 < self.rows:
            self.y += 1
        else:
            self.cells.pop(0)
            self.cells.append([" "] * self.cols)

    def _char(self, char: str) -> None:
        state = self._state
        if state == "text":
            if char == "\x1b":
                self._state = "esc"
            elif char == "\r":
                self.x = 0
            elif char == "\n":
                self._line_feed()
            elif char == "\b":
                self.x = max(0, self.x - 1)
            elif char == "\t":
                self.x = min(self.cols - 1, (self.x // 8 + 1) * 8)
            elif char >= " " and char != "\x7f":
                self._put(char)
        elif state == "esc":
            if char == "[":
                self._state, self._params = "csi", ""
            elif char == "]":
                self._state = "osc"
            elif char in "()":
                self._state = "charset"
            else:
                self._state = "text"  # ESC 7 / 8 / = / > ...
        elif state == "charset":
            self._state = "text"
        elif state == "osc":
            if char == "\x07":
                self._state = "text"
            elif char == "\x1b":
                self._state = "osc_esc"
        elif state == "osc_esc":
            self._state = "text"
        elif state == "csi":
            if "\x40" <= char <= "\x7e":
                self._state = "text"
                self._csi(self._params, char)
            else:
                self._params += char

    def _csi(self, params: str, final: str) -> None:
        private = params[:1] in {"?", ">", "="}
        numbers = [int(p) if p.isdigit() else 0 for p in params.lstrip("?>=").split(";")] if params.lstrip("?>=") else []

        def arg(index: int, default: int) -> int:
            return numbers[index] if index < len(numbers) and numbers[index] > 0 else default

        if final in "Hf":
            self.y = min(self.rows - 1, arg(0, 1) - 1)
            self.x = min(self.cols - 1, arg(1, 1) - 1)
        elif final == "A":
            self.y = max(0, self.y - arg(0, 1))
        elif final == "B":
            self.y = min(self.rows - 1, self.y + arg(0, 1))
        elif final == "C":
            self.x = min(self.cols - 1, self.x + arg(0, 1))
        elif final == "D":
            self.x = max(0, self.x - arg(0, 1))
        elif final == "G":
            self.x = min(self.cols - 1, arg(0, 1) - 1)
        elif final == "d":
            self.y = min(self.rows - 1, arg(0, 1) - 1)
        elif final == "J":
            mode = numbers[0] if numbers else 0
            if mode == 2 or mode == 3:
                self.cells = [[" "] * self.cols for _ in range(self.rows)]
            elif mode == 0:
                self.cells[self.y][self.x :] = [" "] * (self.cols - self.x)
                for row in range(self.y + 1, self.rows):
                    self.cells[row] = [" "] * self.cols
            elif mode == 1:
                self.cells[self.y][: self.x + 1] = [" "] * (self.x + 1)
                for row in range(self.y):
                    self.cells[row] = [" "] * self.cols
        elif final == "K":
            mode = numbers[0] if numbers else 0
            if mode == 0:
                self.cells[self.y][self.x :] = [" "] * (self.cols - self.x)
            elif mode == 1:
                self.cells[self.y][: self.x + 1] = [" "] * (self.x + 1)
            else:
                self.cells[self.y] = [" "] * self.cols
        elif final == "X":
            count = arg(0, 1)
            for offset in range(count):
                if self.x + offset < self.cols:
                    self.cells[self.y][self.x + offset] = " "
        elif final in "hl" and private:
            enable = final == "h"
            if 1049 in numbers or 47 in numbers:
                if enable:
                    self.alt_screen_entered = True
                    self.cells = [[" "] * self.cols for _ in range(self.rows)]
                else:
                    self.alt_screen_left = True
            if 25 in numbers:
                self.cursor_hidden = not enable
        # m (colours), others: ignored


# ----------------------------------------------------------------------- session


class PtySession:
    """A program running inside a pseudo console of ``cols`` x ``rows`` cells."""

    def __init__(self, argv: Sequence[str], env: Mapping[str, str], cwd: Path | None = None, cols: int = 100, rows: int = 30) -> None:
        if not PTY_AVAILABLE:
            msg = "pseudo consoles are only implemented on Windows"
            raise RuntimeError(msg)
        self.screen = VtScreen(cols, rows)
        self.raw = bytearray()
        self._lock = threading.Lock()
        self._closed = False
        self._console_closed = False
        self._start(argv, env, cwd, cols, rows)
        self._reader = threading.Thread(target=self._pump, daemon=True)
        self._reader.start()

    # -- Windows plumbing (ctypes) ------------------------------------------------

    def _start(self, argv: Sequence[str], env: Mapping[str, str], cwd: Path | None, cols: int, rows: int) -> None:
        import ctypes
        from ctypes import wintypes

        k32 = ctypes.WinDLL("kernel32", use_last_error=True)
        self._k32 = k32
        self._ctypes = ctypes
        self._wintypes = wintypes

        class COORD(ctypes.Structure):
            _fields_ = [("X", ctypes.c_short), ("Y", ctypes.c_short)]

        class STARTUPINFOW(ctypes.Structure):
            _fields_ = [
                ("cb", wintypes.DWORD),
                ("lpReserved", wintypes.LPWSTR),
                ("lpDesktop", wintypes.LPWSTR),
                ("lpTitle", wintypes.LPWSTR),
                ("dwX", wintypes.DWORD),
                ("dwY", wintypes.DWORD),
                ("dwXSize", wintypes.DWORD),
                ("dwYSize", wintypes.DWORD),
                ("dwXCountChars", wintypes.DWORD),
                ("dwYCountChars", wintypes.DWORD),
                ("dwFillAttribute", wintypes.DWORD),
                ("dwFlags", wintypes.DWORD),
                ("wShowWindow", wintypes.WORD),
                ("cbReserved2", wintypes.WORD),
                ("lpReserved2", ctypes.c_void_p),
                ("hStdInput", wintypes.HANDLE),
                ("hStdOutput", wintypes.HANDLE),
                ("hStdError", wintypes.HANDLE),
            ]

        class STARTUPINFOEXW(ctypes.Structure):
            _fields_ = [("StartupInfo", STARTUPINFOW), ("lpAttributeList", ctypes.c_void_p)]

        class PROCESS_INFORMATION(ctypes.Structure):  # noqa: N801 - Win32 name
            _fields_ = [
                ("hProcess", wintypes.HANDLE),
                ("hThread", wintypes.HANDLE),
                ("dwProcessId", wintypes.DWORD),
                ("dwThreadId", wintypes.DWORD),
            ]

        self._COORD = COORD
        void_p = ctypes.c_void_p
        k32.CreatePipe.argtypes = [ctypes.POINTER(wintypes.HANDLE), ctypes.POINTER(wintypes.HANDLE), void_p, wintypes.DWORD]
        k32.CreatePseudoConsole.argtypes = [COORD, wintypes.HANDLE, wintypes.HANDLE, wintypes.DWORD, ctypes.POINTER(void_p)]
        k32.CreatePseudoConsole.restype = ctypes.c_long
        k32.ResizePseudoConsole.argtypes = [void_p, COORD]
        k32.ResizePseudoConsole.restype = ctypes.c_long
        k32.ClosePseudoConsole.argtypes = [void_p]
        k32.InitializeProcThreadAttributeList.argtypes = [void_p, wintypes.DWORD, wintypes.DWORD, ctypes.POINTER(ctypes.c_size_t)]
        k32.UpdateProcThreadAttribute.argtypes = [void_p, wintypes.DWORD, ctypes.c_size_t, void_p, ctypes.c_size_t, void_p, void_p]
        k32.CreateProcessW.argtypes = [
            wintypes.LPCWSTR,
            wintypes.LPWSTR,
            void_p,
            void_p,
            wintypes.BOOL,
            wintypes.DWORD,
            void_p,
            wintypes.LPCWSTR,
            void_p,
            ctypes.POINTER(PROCESS_INFORMATION),
        ]
        k32.ReadFile.argtypes = [wintypes.HANDLE, void_p, wintypes.DWORD, ctypes.POINTER(wintypes.DWORD), void_p]
        k32.WriteFile.argtypes = [wintypes.HANDLE, void_p, wintypes.DWORD, ctypes.POINTER(wintypes.DWORD), void_p]
        k32.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
        k32.GetExitCodeProcess.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)]
        k32.TerminateProcess.argtypes = [wintypes.HANDLE, wintypes.UINT]
        k32.CloseHandle.argtypes = [wintypes.HANDLE]

        in_read, in_write = wintypes.HANDLE(), wintypes.HANDLE()
        out_read, out_write = wintypes.HANDLE(), wintypes.HANDLE()
        if not k32.CreatePipe(ctypes.byref(in_read), ctypes.byref(in_write), None, 0):
            raise ctypes.WinError(ctypes.get_last_error())
        if not k32.CreatePipe(ctypes.byref(out_read), ctypes.byref(out_write), None, 0):
            raise ctypes.WinError(ctypes.get_last_error())
        hpc = void_p()
        result = k32.CreatePseudoConsole(COORD(cols, rows), in_read, out_write, 0, ctypes.byref(hpc))
        if result != 0:
            msg = f"CreatePseudoConsole failed: 0x{result & 0xFFFFFFFF:08x}"
            raise OSError(msg)
        k32.CloseHandle(in_read)
        k32.CloseHandle(out_write)
        self._hpc, self._in_write, self._out_read = hpc, in_write, out_read

        size = ctypes.c_size_t()
        k32.InitializeProcThreadAttributeList(None, 1, 0, ctypes.byref(size))
        self._attr_buffer = ctypes.create_string_buffer(size.value)
        if not k32.InitializeProcThreadAttributeList(self._attr_buffer, 1, 0, ctypes.byref(size)):
            raise ctypes.WinError(ctypes.get_last_error())
        pseudoconsole_attribute = 0x00020016
        if not k32.UpdateProcThreadAttribute(self._attr_buffer, 0, pseudoconsole_attribute, hpc, ctypes.sizeof(void_p), None, None):
            raise ctypes.WinError(ctypes.get_last_error())

        startup = STARTUPINFOEXW()
        startup.StartupInfo.cb = ctypes.sizeof(STARTUPINFOEXW)
        startup.StartupInfo.dwFlags = 0x100  # STARTF_USESTDHANDLES with null handles: take the pseudo console's
        startup.lpAttributeList = ctypes.cast(self._attr_buffer, void_p)
        info = PROCESS_INFORMATION()
        command = ctypes.create_unicode_buffer(_quote_command(argv))
        environment = "".join(f"{key}={value}\0" for key, value in env.items()) + "\0"
        env_block = ctypes.create_unicode_buffer(environment, len(environment))
        flags = 0x00080000 | 0x00000400  # EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT
        ok = k32.CreateProcessW(None, command, None, None, False, flags, env_block, str(cwd) if cwd else None, ctypes.byref(startup), ctypes.byref(info))
        if not ok:
            raise ctypes.WinError(ctypes.get_last_error())
        k32.CloseHandle(info.hThread)
        self._process = info.hProcess
        self.pid = int(info.dwProcessId)

    def _pump(self) -> None:
        ctypes, wintypes = self._ctypes, self._wintypes
        buffer = ctypes.create_string_buffer(8192)
        count = wintypes.DWORD()
        while True:
            if not self._k32.ReadFile(self._out_read, buffer, len(buffer), ctypes.byref(count), None) or count.value == 0:
                return
            chunk = buffer.raw[: count.value]
            with self._lock:
                self.raw.extend(chunk)
                self.screen.feed(chunk)

    # -- API ---------------------------------------------------------------------

    def send(self, data: bytes) -> None:
        """Types ``data`` (use the KEY_* constants for special keys)."""
        ctypes, wintypes = self._ctypes, self._wintypes
        written = wintypes.DWORD()
        self._k32.WriteFile(self._in_write, data, len(data), ctypes.byref(written), None)

    def snapshot(self) -> str:
        with self._lock:
            return self.screen.text()

    def raw_text(self) -> str:
        with self._lock:
            return bytes(self.raw).decode("utf-8", errors="replace")

    def wait_for(self, predicate: Callable[[str], bool] | str, timeout: float = 10.0) -> bool:
        """Wait until the screen text satisfies ``predicate`` (or contains the given string)."""
        check = (lambda text: predicate in text) if isinstance(predicate, str) else predicate
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if check(self.snapshot()):
                return True
            time.sleep(0.03)
        return check(self.snapshot())

    def resize(self, cols: int, rows: int) -> None:
        self._k32.ResizePseudoConsole(self._hpc, self._COORD(cols, rows))
        with self._lock:
            self.screen.resize(cols, rows)

    def wait_exit(self, timeout: float = 10.0) -> int | None:
        """Exit code once the program ended, ``None`` when it is still running after ``timeout``."""
        wait_timeout = 0x102
        if self._k32.WaitForSingleObject(self._process, int(timeout * 1000)) == wait_timeout:
            return None
        code = self._wintypes.DWORD()
        self._k32.GetExitCodeProcess(self._process, self._ctypes.byref(code))
        return int(code.value)

    def close_terminal(self) -> None:
        """Close the pseudo console like closing the terminal window: the program gets the console-close event."""
        if not self._console_closed:
            self._console_closed = True
            self._k32.ClosePseudoConsole(self._hpc)

    def close(self) -> None:
        """Kill the program when it is still alive and release every handle (safe to call twice)."""
        if self._closed:
            return
        self._closed = True
        if self._k32.WaitForSingleObject(self._process, 0) == 0x102:
            self._k32.TerminateProcess(self._process, 1)
        self._k32.CloseHandle(self._process)
        self.close_terminal()  # also ends the output pipe, so the reader returns
        self._reader.join(timeout=3.0)
        with contextlib.suppress(Exception):
            self._k32.CloseHandle(self._in_write)
            self._k32.CloseHandle(self._out_read)


def _quote_command(argv: Sequence[str]) -> str:
    """Windows command line quoting (CommandLineToArgvW rules) for the arguments we use."""
    parts = []
    for arg in argv:
        if arg and not any(char in arg for char in ' \t"'):
            parts.append(arg)
        else:
            parts.append('"' + arg.replace('"', '\\"') + '"')
    return " ".join(parts)
