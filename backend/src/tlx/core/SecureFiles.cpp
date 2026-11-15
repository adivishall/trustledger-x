// TrustLedger X — core/SecureFiles.cpp (see header for the contract)
#include "tlx/core/SecureFiles.h"

#include "tlx/core/Errors.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <fstream>
#include <random>
#include <system_error>

namespace tlx::securefs {

namespace fs = std::filesystem;

namespace {

int openFlags(int extra) {
    int f = O_WRONLY | extra;
#ifdef O_CLOEXEC
    f |= O_CLOEXEC;
#endif
#ifdef O_NOFOLLOW
    f |= O_NOFOLLOW;
#endif
    return f;
}

void writeAllAndSync(int fd, const std::string& data, const fs::path& path) {
    std::size_t done = 0;
    while (done < data.size()) {
        const ssize_t n = ::write(fd, data.data() + done, data.size() - done);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            ::close(fd);
            throw StorageException("Write failed for " + path.string() + " (disk full?)");
        }
        done += static_cast<std::size_t>(n);
    }
    if (::fsync(fd) != 0) {
        ::close(fd);
        throw StorageException("fsync failed for " + path.string());
    }
    if (::close(fd) != 0) throw StorageException("close failed for " + path.string());
}

std::string tempSuffix() {
    static thread_local std::mt19937_64 rng{std::random_device{}()};
    static const char* hex = "0123456789abcdef";
    std::string s = ".tmp-";
    for (int i = 0; i < 12; ++i) s.push_back(hex[rng() & 0xF]);
    return s;
}

} // namespace

void createPrivateDirectories(const fs::path& dir) {
    if (dir.empty()) return;
    std::error_code ec;
    if (fs::is_directory(dir, ec)) return;
    const fs::path parent = dir.parent_path();
    if (!parent.empty() && parent != dir) createPrivateDirectories(parent);
    if (::mkdir(dir.c_str(), 0700) != 0 && errno != EEXIST) {
        throw StorageException("Cannot create directory " + dir.string() + ": " + std::strerror(errno));
    }
    if (!fs::is_directory(dir, ec)) throw StorageException(dir.string() + " exists but is not a directory");
}

void writeNewPrivateFile(const fs::path& path, const std::string& data) {
    const int fd = ::open(path.c_str(), openFlags(O_CREAT | O_EXCL | O_TRUNC), 0600);
    if (fd < 0) {
        if (errno == EEXIST) throw StorageException("Refusing to overwrite existing file " + path.string());
        throw StorageException("Cannot create " + path.string() + ": " + std::strerror(errno));
    }
    ::fchmod(fd, 0600);
    writeAllAndSync(fd, data, path);
}

void replacePrivateFileAtomic(const fs::path& path, const std::string& data) {
    const fs::path tmp = path.string() + tempSuffix();
    writeNewPrivateFile(tmp, data);
    std::error_code ec;
    fs::rename(tmp, path, ec);
    if (ec) {
        fs::remove(tmp, ec);
        throw StorageException("Cannot replace " + path.string());
    }
}

void appendPrivateFile(const fs::path& path, const std::string& data) {
    const int fd = ::open(path.c_str(), openFlags(O_CREAT | O_APPEND), 0600);
    if (fd < 0) throw StorageException("Cannot open " + path.string() + " for appending: " + std::strerror(errno));
    writeAllAndSync(fd, data, path);
}

void ensurePrivateFile(const fs::path& path) {
    const int fd = ::open(path.c_str(), openFlags(O_CREAT | O_EXCL), 0600);
    if (fd >= 0) {
        ::fchmod(fd, 0600);
        ::close(fd);
        return;
    }
    if (errno != EEXIST) throw StorageException("Cannot create " + path.string() + ": " + std::strerror(errno));
}

std::string readFirstLine(const fs::path& path) {
    std::ifstream in(path);
    if (!in) throw StorageException("Cannot read " + path.string());
    std::string line;
    std::getline(in, line);
    while (!line.empty() && (line.back() == '\n' || line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) {
        line.pop_back();
    }
    return line;
}

bool isHex64(const std::string& s) {
    if (s.size() != 64) return false;
    for (char c : s) {
        const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        if (!hex) return false;
    }
    return true;
}

int permissionBits(const fs::path& path) {
    struct stat st {};
    if (::stat(path.c_str(), &st) != 0) return -1;
    return static_cast<int>(st.st_mode & 07777);
}

} // namespace tlx::securefs
