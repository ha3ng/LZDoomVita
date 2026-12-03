// [Vita] No terminal on the console. Just enough termios for the text-mode
// startup screen to compile; every call reports failure.
#pragma once
typedef unsigned int tcflag_t;
typedef unsigned char cc_t;
#define NCCS 32
struct termios { tcflag_t c_iflag, c_oflag, c_cflag, c_lflag; cc_t c_cc[NCCS]; };
#define ICANON 0x0002
#define ECHO   0x0008
#define TCSANOW 0
#ifdef __cplusplus
extern "C" {
#endif
static inline int tcgetattr(int fd, struct termios *t) { (void)fd; (void)t; return -1; }
static inline int tcsetattr(int fd, int act, const struct termios *t) { (void)fd; (void)act; (void)t; return -1; }
#ifdef __cplusplus
}
#endif
