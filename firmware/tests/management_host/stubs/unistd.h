#pragma once
#include <io.h>
#include <direct.h>
#define open _open
#define close _close
#define read _read
#define write _write
#define fileno _fileno
#define mkdir(path,mode) _mkdir(path)
static int fail_sync;
static inline int fsync(int fd){return fail_sync?-1:_commit(fd);}

