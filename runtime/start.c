/* SPDX-License-Identifier: GPL-3.0-or-later
 * What a finished game app needs before the kit's own start: where its files lie (inside the app), and a way to tell the
 * player when it stops. A fatal signal turns this process into the launcher, which explains it and offers the log. */
#ifdef __APPLE__
#include <execinfo.h>
#include <limits.h>
#include <mach-o/dyld.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define LAUNCHER_ID "stunttrackdrivermac.launcher"
static char launcher[PATH_MAX];
static volatile sig_atomic_t leaving;

/* Quitting ends the program while the game's thread still draws and mixes, so one of the two can trip over what is
 * already gone. Nothing is lost by then: that is no crash. */
static void leave(void) { leaving = 1; }
void start_watch_exit(void) { atexit(leave); }          /* late, so that it runs first */
static void quit(int sig) { if (leaving) _exit(0); signal(sig, SIG_DFL); raise(sig); }

static void stopped(int sig) {
    if (leaving) _exit(0);
    signal(sig, SIG_DFL);
    alarm(5);                                /* give up rather than hang if the backtrace deadlocks */
    static const char note[] = "\n[crash] fatal signal, host backtrace:\n";
    write(2, note, sizeof note - 1);
    void *frames[64];
    backtrace_symbols_fd(frames, backtrace(frames, 64), 2);
    alarm(0);
    sigset_t all;
    sigfillset(&all);
    pthread_sigmask(SIG_UNBLOCK, &all, NULL);
    if (*launcher) execl(launcher, launcher, "--crashed", getenv("HWSTD_GAME"), (char *)NULL);
    /* macOS runs a new download from a temporary place, which is gone once the launcher has closed */
    execl("/usr/bin/open", "open", "-b", LAUNCHER_ID, "--args", "--crashed", getenv("HWSTD_GAME"), (char *)NULL);
    raise(sig);
}

static const int signals[] = {SIGABRT, SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGTRAP};

__attribute__((constructor)) static void start(void) {
    for (unsigned i = 0; i < sizeof signals / sizeof *signals; i++) signal(signals[i], quit);
    char path[PATH_MAX], real[PATH_MAX];
    uint32_t n = sizeof path;
    if (_NSGetExecutablePath(path, &n) || !realpath(path, real)) return;
    char *in = strstr(real, "/Contents/MacOS/");
    if (!in) return;                         /* a development build: work/run.sh says where */
    strcpy(in, "/Contents/Resources/game");
    setenv("NFSPC_GAME_DIR", real, 0);
    if (getenv("NFSPC_HEADLESS")) return;
    if (!getenv("HWSTD_GAME")) setenv("HWSTD_GAME", "", 1);
    if (getenv("HWSTD_LAUNCHER")) strlcpy(launcher, getenv("HWSTD_LAUNCHER"), sizeof launcher);
    stack_t s = {.ss_size = 65536};
    s.ss_sp = malloc(s.ss_size);
    if (s.ss_sp) sigaltstack(&s, NULL);
    struct sigaction a = {.sa_handler = stopped, .sa_flags = SA_ONSTACK};
    sigemptyset(&a.sa_mask);
    for (unsigned i = 0; i < sizeof signals / sizeof *signals; i++) sigaction(signals[i], &a, NULL);
    if (getenv("HWSTD_SELFTEST")) { fprintf(stderr, "[x86] fatal: crash message test\n"); abort(); }
}
#else
void start_watch_exit(void) {}
#endif
