#ifndef SPOTIC_EXIT_CODES_H
#define SPOTIC_EXIT_CODES_H

/**
 * @file exit_codes.h
 * @brief Process exit codes shared by every spotic command (documented in the README).
 */

#define SPOTIC_EXIT_OK 0          /**< Command completed. */
#define SPOTIC_EXIT_USAGE 1       /**< Bad arguments, invalid URI/key, unsupported platform. */
#define SPOTIC_EXIT_NETWORK 2     /**< WebSocket failure, or Soloist binary missing / download failed. */
#define SPOTIC_EXIT_PROTOCOL 3    /**< Not logged in, Soloist error, or Soloist failed to start. */
#define SPOTIC_EXIT_EXPIRED 4     /**< Soloist build expired (exit code 10 of the daemon). */

#endif /* SPOTIC_EXIT_CODES_H */
