// A second image for the path_translate test: calls made from here are not
// from the main executable, so they get real paths and the real HOME.
#include <stdlib.h>
#include <sys/types.h>
#include <unistd.h>

const char* other_image_getenv_home(void) {
    return getenv("HOME");
}

char* other_image_realpath(const char* path, char* resolved) {
    return realpath(path, resolved);
}

ssize_t other_image_readlink(const char* path, char* buf, size_t size) {
    return readlink(path, buf, size);
}
