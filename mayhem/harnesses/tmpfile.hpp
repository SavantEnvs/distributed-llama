// Scratch-file helper: the tokenizer and model loaders only take a path, so each input is
// written to a fresh mkstemp() file under $TMPDIR (fallback /tmp) and removed afterwards.
#ifndef MAYHEM_TMPFILE_HPP
#define MAYHEM_TMPFILE_HPP
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <unistd.h>

class ScratchFile {
public:
    std::string path;
    ScratchFile(const uint8_t *data, size_t size) {
        const char *dir = getenv("TMPDIR");
        if (dir == nullptr || dir[0] == '\0')
            dir = "/tmp";
        path = std::string(dir) + "/dllama-fuzz-XXXXXX";
        int fd = mkstemp(&path[0]);
        if (fd < 0) {
            perror("mkstemp");
            abort();
        }
        size_t off = 0;
        while (off < size) {
            ssize_t w = write(fd, data + off, size - off);
            if (w <= 0) {
                perror("write");
                abort();
            }
            off += (size_t)w;
        }
        close(fd);
    }
    ~ScratchFile() { unlink(path.c_str()); }
};
#endif
