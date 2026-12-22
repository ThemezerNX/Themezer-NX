// Force-included in updates_test and files_test: the SD card's folders that the test maps (/Themes, ...) are folders of
// the test's, as hooks.h has it for the desktop app (without hooks.h's SDL_image, SDL_ttf and curl). The system's headers
// come first, so the macros only touch the code.
#pragma once
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#ifdef TZ_NO_PREVIEWS
#include <filesystem>
#define stat(path, out) stat(testSd(path), out)
#endif

const char* testSd(const char* path);
int testRename(const char* from, const char* to);
#define access(path, mode) access(testSd(path), mode)
#define fopen(path, mode) fopen(testSd(path), mode)
#define mkdir(path, mode) mkdir(testSd(path), mode)
#define rename(from, to) testRename(from, to)
#define unlink(path) unlink(testSd(path))
#define rmdir(path) rmdir(testSd(path))
#define opendir(path) opendir(testSd(path))
