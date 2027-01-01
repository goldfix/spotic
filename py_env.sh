#!/usr/bin/env bash
# Helper script to create/sync and activate .venv using uv
# Compatible with macOS/Linux (zsh, bash) and Windows (MSYS2 / Git Bash)

if [ -n "${ZSH_VERSION:-}" ]; then
    _SCRIPT_SRC="${(%):-%x}"
else
    _SCRIPT_SRC="${BASH_SOURCE[0]:-$0}"
fi
SCRIPT_DIR="$(cd "$(dirname "${_SCRIPT_SRC}")" && pwd)"
if [ -z "${SCRIPT_DIR}" ]; then
    echo "Error: cannot find the folder of py_env.sh."
    return 1 2>/dev/null || exit 1
fi
ACTION="${1:-}"
PYTHON_VERSION="${2:-3.12}"
VENV_DIR="${SCRIPT_DIR}/.venv"

# Sourced or executed? It must be decided here, at the top level of the script: inside a function
# "(return 0)" always succeeds, so the test would say "sourced" even when the script is executed.
_SOURCED=0
if [ -n "${ZSH_VERSION:-}" ]; then
    case "${ZSH_EVAL_CONTEXT:-}" in
        *:file*) _SOURCED=1 ;;
    esac
elif [ -n "${BASH_VERSION:-}" ]; then
    (return 0 2>/dev/null) && _SOURCED=1
fi

# True when the script is sourced, false when it is executed.
_is_sourced() {
    [ "${_SOURCED}" -eq 1 ]
}

# Ends the script with a status. A "return" inside a function only leaves the function, so a
# sourced script must also run "return" at its top level (see _stop below): "_py_return N" alone
# does not stop the script when it is sourced.
_py_return() {
    local code="${1:-0}"
    if _is_sourced; then
        return "${code}"
    else
        exit "${code}"
    fi
}

usage() {
    echo "Usage: source py_env.sh [init|active] [python_version]"
    echo "  init [version]   - Recreate .venv, sync dependencies, activate, load .env (default: 3.12)"
    echo "  active           - Activate .venv and load .env"
}

_is_windows() {
    case "$(uname -s 2>/dev/null)" in
        MINGW*|MSYS*|CYGWIN*) return 0 ;;
        *) return 1 ;;
    esac
}

_venv_activate_script() {
    if _is_windows; then
        printf '%s' "${VENV_DIR}/Scripts/activate"
    else
        printf '%s' "${VENV_DIR}/bin/activate"
    fi
}

_venv_python() {
    if _is_windows; then
        printf '%s' "${VENV_DIR}/Scripts/python.exe"
    else
        printf '%s' "${VENV_DIR}/bin/python"
    fi
}

_trim() {
    local s="$1"
    s="${s#"${s%%[![:space:]]*}"}"
    s="${s%"${s##*[![:space:]]}"}"
    printf '%s' "${s}"
}

# Adds the folders of MSVC_BIN_PATHS (Windows only) in front of PATH, once each. The value is
# a list separated by ';' with Windows paths ("d:/..."); they are written in the MSYS form
# ("/d/...") that the shell needs. Spaces in folder names are kept.
_add_msvc_bin_paths() {
    local list="$1" entry drive add=""
    while IFS= read -r entry; do
        entry="$(_trim "${entry}")"
        [ -z "${entry}" ] && continue
        entry="${entry//\\//}"
        case "${entry}" in
            [A-Za-z]:/*)
                drive="$(printf '%s' "${entry:0:1}" | tr '[:upper:]' '[:lower:]')"
                entry="/${drive}${entry:2}"
                ;;
        esac
        entry="${entry%/}"
        case ":${PATH}:${add}:" in
            *":${entry}:"*) continue ;;
        esac
        add="${add:+${add}:}${entry}"
    done <<EOF
$(printf '%s' "${list}" | tr ';' '\n')
EOF
    [ -n "${add}" ] && export PATH="${add}:${PATH}"
    return 0
}

_is_valid_var_name() {
    local name="$1"
    case "${name}" in
        ""|[0-9]*|*[!A-Za-z0-9_]*|*-*|*.*|*" "*|*"	"*) return 1 ;;
        *) return 0 ;;
    esac
}

_load_dotenv() {
    local env_file="${SCRIPT_DIR}/.env"
    [ -f "${env_file}" ] || return 0

    local is_win=0
    _is_windows && is_win=1

    local line key val
    while IFS= read -r line || [ -n "${line}" ]; do
        case "${line}" in
            *"$(printf '\r')") line="${line%$'\r'}" ;;
        esac
        line="$(_trim "${line}")"
        [ -z "${line}" ] && continue
        case "${line}" in
            \#*) continue ;;
            export\ *) line="$(_trim "${line#export }")" ;;
        esac

        if [ "${is_win}" -eq 0 ]; then
            case "${line}" in
                INCLUDE=*|LIB=*|LIBPATH=*|VCINSTALLDIR=*|WindowsSdkDir=*) continue ;;
            esac
        fi

        case "${line}" in
            *=*) ;;
            *) continue ;;
        esac

        key="$(_trim "${line%%=*}")"
        val="$(_trim "${line#*=}")"

        _is_valid_var_name "${key}" || continue

        if [ "${#val}" -ge 2 ]; then
            case "${val}" in
                \"*\"|\'*\')
                    if [ "${val:0:1}" = "${val#${val%?}}" ]; then
                        val="${val#?}"
                        val="${val%?}"
                    fi
                    ;;
            esac
        fi

        if [ "${key}" = "MSVC_BIN_PATHS" ] && [ "${is_win}" -eq 1 ]; then
            _add_msvc_bin_paths "${val}"
        fi

        if [ "${key}" = "PATH" ]; then
            [ -z "${val}" ] && continue
            if [ "${is_win}" -eq 0 ]; then
                case "${val}" in
                    *\\*|*";"*) continue ;;
                esac
            fi
            case ":${PATH}:" in
                *":${val}:"*) ;;
                *) export PATH="${val}:${PATH}" ;;
            esac
            continue
        fi

        export "${key}=${val}"
    done < "${env_file}"

    echo "--> Loaded ${env_file}"
}

_sync_deps() {
    local py_bin
    py_bin="$(_venv_python)"
    if [ -f "${SCRIPT_DIR}/pyproject.toml" ]; then
        echo "--> Syncing dependencies with uv..."
        UV_PROJECT_ENVIRONMENT="${VENV_DIR}" uv sync --python "${PYTHON_VERSION}" || return 1
    elif [ -f "${SCRIPT_DIR}/requirements.txt" ]; then
        echo "--> Installing requirements.txt..."
        uv pip install --python "${py_bin}" -r "${SCRIPT_DIR}/requirements.txt" || return 1
    fi
}

_init_env() {
    command -v uv >/dev/null 2>&1 || {
        echo "Error: 'uv' not found in PATH."
        return 1
    }

    # Leave any active environment before the folder is removed. On Windows VIRTUAL_ENV is written
    # as D:\..., VENV_DIR as /d/..., so the two cannot be compared; our environment is activated
    # again right after, so leaving another one is harmless.
    if [ -n "${VIRTUAL_ENV:-}" ] && command -v deactivate >/dev/null 2>&1; then
        deactivate
    fi

    if [ -d "${VENV_DIR}" ]; then
        echo "--> Removing existing .venv..."
        rm -rf "${VENV_DIR}" || return 1
    fi

    echo "--> Creating .venv (Python ${PYTHON_VERSION})..."
    uv venv --python "${PYTHON_VERSION}" "${VENV_DIR}" || return 1
    _sync_deps || return 1
}

_activate_env() {
    local act_script
    act_script="$(_venv_activate_script)"

    if [ ! -d "${VENV_DIR}" ] || [ ! -f "${act_script}" ]; then
        echo "Error: .venv not found. Run 'source py_env.sh init [version]'."
        return 1
    fi

    # shellcheck disable=SC1090
    source "${act_script}"

    if ! command -v uv >/dev/null 2>&1; then
        for d in "/opt/homebrew/bin" "${HOME}/.local/bin" "/usr/local/bin" "${USERPROFILE:-}/.local/bin"; do
            if [ -x "${d}/uv" ] || [ -x "${d}/uv.exe" ]; then
                export PATH="${PATH}:${d}"
                break
            fi
        done
    fi
}

# Stops the script with status 1 (the "return" must be at the top level, not in a function).
# Use as: command || { _stop; return $? 2>/dev/null || true; }
_stop() {
    _py_return 1
}

case "${ACTION}" in
    ""|"-h"|"--help"|"help")
        usage
        _stop
        return $? 2>/dev/null || true
        ;;
    init|active|activate)
        if ! _is_sourced; then
            echo "Warning: run it with 'source py_env.sh ${ACTION}'; executed, it cannot activate the environment in your shell."
        fi
        if [ "${ACTION}" = "init" ]; then
            _init_env || { _stop; return $? 2>/dev/null || true; }
        fi
        _activate_env || { _stop; return $? 2>/dev/null || true; }
        _load_dotenv
        ;;
    *)
        echo "Unknown action: ${ACTION}"
        usage
        _stop
        return $? 2>/dev/null || true
        ;;
esac
