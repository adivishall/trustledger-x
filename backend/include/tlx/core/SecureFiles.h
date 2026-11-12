#pragma once
// ===========================================================================
// TrustLedger X — core/SecureFiles.h
//
// Small POSIX helpers for runtime state that must be private to the server
// account (keys, databases, credentials, backups, reports, witness logs):
//
//   * Directories the program CREATES get mode 0700. Existing directories are
//     never chmod-ed (development folders are left exactly as they are).
//   * Files the program CREATES get mode 0600, set on the open descriptor, so
//     there is no window in which a key is world-readable (the old code wrote
//     with the default umask and chmod-ed afterwards).
//   * Secrets are created with O_EXCL: an existing key is NEVER overwritten,
//     even if two processes race to create it.
//   * Error messages name the file, never its contents.
//
// The effective mode is still reduced by the process umask; running the
// server with umask 077 (launchd: Umask = 63) is recommended as well.
// ===========================================================================

#include <filesystem>
#include <string>

namespace tlx::securefs {

// Creates `dir` and any missing parents with mode 0700. Existing components
// are left untouched. Throws StorageException on failure.
void createPrivateDirectories(const std::filesystem::path& dir);

// Creates a NEW file with mode 0600 containing `data` (fsync-ed). Throws
// StorageException if the file already exists or cannot be written.
void writeNewPrivateFile(const std::filesystem::path& path, const std::string& data);

// Replaces `path` atomically: writes a fresh 0600 temp file next to it,
// fsyncs, then rename()s over the target.
void replacePrivateFileAtomic(const std::filesystem::path& path, const std::string& data);

// Appends `data` (creating the file 0600 if needed) and fsyncs.
void appendPrivateFile(const std::filesystem::path& path, const std::string& data);

// Creates an EMPTY file with mode 0600 if it does not exist yet (used so that
// SQLite databases and their -wal/-shm files inherit 0600). No-op if present.
void ensurePrivateFile(const std::filesystem::path& path);

// Reads the first line of a key file (trailing whitespace removed).
std::string readFirstLine(const std::filesystem::path& path);

// True for exactly 64 hexadecimal characters.
bool isHex64(const std::string& s);

// Permission bits of an existing path (e.g. 0600), or -1.
int permissionBits(const std::filesystem::path& path);

} // namespace tlx::securefs
