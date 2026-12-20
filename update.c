/* Self-update from the GitHub releases of DavLink/egg-island.
 *
 * No libraries: it runs the system's curl and tar as child processes (Windows 10 1803+ ships curl.exe and
 * tar.exe, whose bsdtar also unpacks zip files; Linux has both almost everywhere), with no console window.
 *
 * Check: the GitHub API's latest release -> its tag (vX.Y.Z) and the download for this system
 *   (-windows-x64.zip, -linux-x64.AppImage when running as an AppImage, else -linux-x64.tar.gz).
 *   A newer version stops at UP_AVAILABLE: the player decides.
 * Install: download into <program folder>/update/, unpack, and move each file of its EggIsland/ folder over its
 *   namesake. The old file is renamed *.old first (Windows allows that even for the running .exe and the loaded
 *   SDL2.dll); on any error the renames are undone. The player's settings and save states aren't in the archive.
 *   An AppImage is downloaded next to itself and renamed over itself.
 * The next start removes the *.old files and the update/ folder (update_cleanup). */
#include "update.h"
#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#define SEP "\\"
#else
#include <dirent.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#define SEP "/"
#endif

#define REPO_API "https://api.github.com/repos/DavLink/egg-island/releases/latest"
#define REPO_DL  "https://github.com/DavLink/egg-island/releases/download/"
#define MAXFILES 64

static SDL_atomic_t state;              /* UpdateState; the strings below are written before it changes */
static char cur_ver[32], new_ver[32], err[200], url[600], asset[160];
static char base[1024];                 /* program folder, ending with a separator */
static char appimage[1024];             /* $APPIMAGE when running as one */

static void fail(const char *msg) {
    snprintf(err, sizeof err, "%s", msg);
    SDL_AtomicSet(&state, UP_FAILED);
}

/* ---- processes and files ------------------------------------------------------------------------------ */

#ifdef _WIN32
static wchar_t *wide(const char *s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    wchar_t *w = n > 0 ? malloc((size_t)n * sizeof *w) : NULL;
    if (w) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}
/* starts a program (found like CreateProcess finds it: System32 before the PATH); wait: its exit code, else 0;
 * -1 if it couldn't start */
static int spawn(const char *const *argv, int wait, const char *dir) {
    char cmd[4096];
    size_t len = 0;
    for (int i = 0; argv[i]; i++) {
        int n = snprintf(cmd + len, sizeof cmd - len, "%s\"%s\"", i ? " " : "", argv[i]);
        if (n < 0 || (size_t)n >= sizeof cmd - len) return -1;
        len += (size_t)n;
    }
    wchar_t *wcmd = wide(cmd), *wdir = dir ? wide(dir) : NULL;
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    int r = -1;
    if (wcmd && CreateProcessW(NULL, wcmd, NULL, NULL, FALSE, wait ? CREATE_NO_WINDOW : 0, NULL, wdir, &si, &pi)) {
        r = 0;
        if (wait) {
            DWORD code = 1;
            WaitForSingleObject(pi.hProcess, INFINITE);
            GetExitCodeProcess(pi.hProcess, &code);
            r = (int)code;
        }
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
    free(wcmd);
    free(wdir);
    return r;
}
static int u_rename(const char *a, const char *b) {
    wchar_t *wa = wide(a), *wb = wide(b);
    int ok = wa && wb && MoveFileExW(wa, wb, MOVEFILE_REPLACE_EXISTING);
    free(wa); free(wb);
    return ok ? 0 : -1;
}
static void u_remove(const char *p) { wchar_t *w = wide(p); if (w) DeleteFileW(w); free(w); }
static int u_exists(const char *p) {
    wchar_t *w = wide(p);
    int ok = w && GetFileAttributesW(w) != INVALID_FILE_ATTRIBUTES;
    free(w);
    return ok;
}
static void u_mkdir(const char *p) { wchar_t *w = wide(p); if (w) CreateDirectoryW(w, NULL); free(w); }
static void u_rmdir(const char *p) { wchar_t *w = wide(p); if (w) RemoveDirectoryW(w); free(w); }
/* the plain files in dir (names, UTF-8); returns how many */
static int u_list(const char *dir, char names[][128], int max) {
    char pat[1100];
    snprintf(pat, sizeof pat, "%s" SEP "*", dir);
    wchar_t *w = wide(pat);
    WIN32_FIND_DATAW fd;
    HANDLE h = w ? FindFirstFileW(w, &fd) : INVALID_HANDLE_VALUE;
    free(w);
    int n = 0;
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (n < max && WideCharToMultiByte(CP_UTF8, 0, fd.cFileName, -1, names[n], 128, NULL, NULL) > 0) n++;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return n;
}
#else
static int spawn(const char *const *argv, int wait, const char *dir) {
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        if (dir && chdir(dir) != 0) _exit(127);
        if (wait && (!freopen("/dev/null", "w", stdout) || !freopen("/dev/null", "w", stderr))) _exit(127);
        else setsid();
        execvp(argv[0], (char *const *)argv);
        _exit(127);
    }
    if (!wait) return 0;
    int st = 0;
    if (waitpid(pid, &st, 0) < 0) return -1;
    if (!WIFEXITED(st)) return 1;
    return WEXITSTATUS(st) == 127 ? -1 : WEXITSTATUS(st);
}
static int u_rename(const char *a, const char *b) { return rename(a, b); }
static void u_remove(const char *p) { remove(p); }
static int u_exists(const char *p) { return access(p, F_OK) == 0; }
static void u_mkdir(const char *p) { mkdir(p, 0755); }
static void u_rmdir(const char *p) { rmdir(p); }
static int u_list(const char *dir, char names[][128], int max) {
    DIR *d = opendir(dir);
    struct dirent *e;
    int n = 0;
    if (!d) return 0;
    while ((e = readdir(d)) && n < max) {
        char p[1300];
        struct stat sb;
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        if (stat(p, &sb) != 0 || !S_ISREG(sb.st_mode) || strlen(e->d_name) >= 128) continue;
        strcpy(names[n++], e->d_name);
    }
    closedir(d);
    return n;
}
#endif

static int run(const char *const *argv) { return spawn(argv, 1, NULL); }

static void init_paths(void) {
    if (base[0]) return;
    char *b = SDL_GetBasePath();
    snprintf(base, sizeof base, "%s", b ? b : "." SEP);
    SDL_free(b);
    const char *ai = getenv("APPIMAGE");
    snprintf(appimage, sizeof appimage, "%s", ai ? ai : "");
}

/* ---- versions and the release JSON -------------------------------------------------------------------- */

static int ver_parse(const char *v, int out[3]) {
    if (*v == 'v' || *v == 'V') v++;
    return sscanf(v, "%d.%d.%d", &out[0], &out[1], &out[2]) == 3;
}
static int ver_newer(const char *a, const char *b) {           /* a newer than b */
    int x[3], y[3];
    if (!ver_parse(a, x) || !ver_parse(b, y)) return 0;
    for (int i = 0; i < 3; i++) if (x[i] != y[i]) return x[i] > y[i];
    return 0;
}
/* the string value after "key": at or after p; NULL if none */
static const char *json_str(const char *p, const char *key, char *out, size_t size) {
    char k[64];
    snprintf(k, sizeof k, "\"%s\"", key);
    p = strstr(p, k);
    if (!p) return NULL;
    p = strchr(p + strlen(k), ':');
    if (!p) return NULL;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != '"') return NULL;
    const char *e = strchr(++p, '"');
    if (!e || (size_t)(e - p) >= size) return NULL;
    memcpy(out, p, (size_t)(e - p));
    out[e - p] = 0;
    return e;
}
static int ends_with(const char *s, const char *t) {
    size_t a = strlen(s), b = strlen(t);
    return a >= b && !strcmp(s + a - b, t);
}

/* ---- the two background jobs -------------------------------------------------------------------------- */

static int check_job(void *unused) {
    (void)unused;
    char dir[1100], json[1200], tag[64], u[600];
    snprintf(dir, sizeof dir, "%supdate", base);
    snprintf(json, sizeof json, "%s" SEP "latest.json", dir);
    u_mkdir(dir);
    const char *argv[] = { "curl", "-fsSL", "--max-time", "30", "-H", "User-Agent: EggIsland",
                           "-H", "Accept: application/vnd.github+json", "-o", json, REPO_API, NULL };
    int r = run(argv);
    size_t n = 0;
    char *d = r == 0 ? SDL_LoadFile(json, &n) : NULL;
    u_remove(json);
    u_rmdir(dir);
    if (r < 0) { fail("curl was not found on this system."); return 0; }
    if (!d) { fail("Couldn't reach GitHub. Check the internet connection."); return 0; }
#ifdef _WIN32
    const char *suffix = "-windows-x64.zip";
#elif defined(__APPLE__)
    const char *suffix = "-macos-updates-not-supported";    /* no self-update on macOS yet: never matches */
#else
    const char *suffix = appimage[0] ? "-linux-x64.AppImage" : "-linux-x64.tar.gz";
#endif
    url[0] = 0;
    if (json_str(d, "tag_name", tag, sizeof tag))
        for (const char *p = d; (p = json_str(p, "browser_download_url", u, sizeof u)); )
            if (ends_with(u, suffix) && !strncmp(u, REPO_DL, strlen(REPO_DL))) { snprintf(url, sizeof url, "%s", u); break; }
    int have_tag = json_str(d, "tag_name", tag, sizeof tag) != NULL;
    SDL_free(d);
    if (!have_tag || !url[0]) { fail("The latest release has no download for this system."); return 0; }
    snprintf(new_ver, sizeof new_ver, "%s", tag[0] == 'v' ? tag + 1 : tag);
    snprintf(asset, sizeof asset, "%s", strrchr(url, '/') + 1);
    SDL_AtomicSet(&state, ver_newer(new_ver, cur_ver) ? UP_AVAILABLE : UP_LATEST);
    return 0;
}

static int install_job(void *unused) {
    (void)unused;
    char dir[1100], file[1300], src[1200];
    if (appimage[0]) {                                 /* AppImage: one file, replaced in place */
        snprintf(file, sizeof file, "%s.new", appimage);
        const char *argv[] = { "curl", "-fsSL", "--max-time", "600", "-o", file, url, NULL };
        if (run(argv) != 0) { u_remove(file); fail("The download failed."); return 0; }
#ifndef _WIN32
        chmod(file, 0755);
#endif
        if (u_rename(file, appimage) != 0) { u_remove(file); fail("Can't replace the AppImage (no write access)."); return 0; }
        SDL_AtomicSet(&state, UP_READY);
        return 0;
    }
    snprintf(dir, sizeof dir, "%supdate", base);
    snprintf(file, sizeof file, "%s" SEP "%s", dir, asset);
    snprintf(src, sizeof src, "%s" SEP "EggIsland", dir);
    u_mkdir(dir);
    if (!u_exists(dir)) { fail("Can't write to the program folder."); return 0; }
    const char *dl[] = { "curl", "-fsSL", "--max-time", "600", "-o", file, url, NULL };
    if (run(dl) != 0) { u_remove(file); u_rmdir(dir); fail("The download failed."); return 0; }
    const char *x[] = { "tar", "-xf", file, "-C", dir, NULL };
    int r = run(x);
    u_remove(file);
    static char names[MAXFILES][128];
    int n = r == 0 ? u_list(src, names, MAXFILES) : 0;
    if (n == 0) { fail(r < 0 ? "tar was not found on this system." : "Couldn't unpack the download."); return 0; }

    int had[MAXFILES], done;
    for (done = 0; done < n; done++) {                 /* move each file in, keeping the old one as *.old */
        char from[1400], to[1200], old[1300];
        snprintf(from, sizeof from, "%s" SEP "%s", src, names[done]);
        snprintf(to, sizeof to, "%s%s", base, names[done]);
        snprintf(old, sizeof old, "%s.old", to);
        u_remove(old);
        had[done] = u_exists(to);
        if (had[done] && u_rename(to, old) != 0) break;
        if (u_rename(from, to) != 0) { if (had[done]) u_rename(old, to); break; }
    }
    if (done < n) {                                    /* undo what was moved */
        while (done-- > 0) {
            char to[1200], old[1300], back[1400];
            snprintf(to, sizeof to, "%s%s", base, names[done]);
            snprintf(old, sizeof old, "%s.old", to);
            snprintf(back, sizeof back, "%s" SEP "%s", src, names[done]);
            u_rename(to, back);
            if (had[done]) u_rename(old, to);
        }
        fail("Can't replace the program's files (no write access, or a file is in use).");
        return 0;
    }
    u_rmdir(src);
    u_rmdir(dir);
    SDL_AtomicSet(&state, UP_READY);
    return 0;
}

static void start_job(SDL_ThreadFunction fn, UpdateState st) {
    SDL_AtomicSet(&state, st);
    SDL_Thread *t = SDL_CreateThread(fn, "update", NULL);
    if (t) SDL_DetachThread(t);
    else fail("Couldn't start the update.");
}

/* ---- API ---------------------------------------------------------------------------------------------- */

void update_start(const char *version) {
    int s = SDL_AtomicGet(&state);
    int v[3];
    if (s == UP_CHECKING || s == UP_DOWNLOADING || s == UP_READY) return;
    init_paths();
    snprintf(cur_ver, sizeof cur_ver, "%s", version);
    if (!ver_parse(version, v)) { SDL_AtomicSet(&state, UP_DEV); return; }
    start_job(check_job, UP_CHECKING);
}
void update_install(void) {
    if (SDL_AtomicGet(&state) != UP_AVAILABLE) return;
    start_job(install_job, UP_DOWNLOADING);
}
UpdateState update_state(void) { return (UpdateState)SDL_AtomicGet(&state); }
const char *update_version(void) { return new_ver; }
const char *update_error(void) { return err; }

int update_restart(void) {
    char exe[1200];
    init_paths();
    if (appimage[0]) snprintf(exe, sizeof exe, "%s", appimage);
#ifdef _WIN32
    else snprintf(exe, sizeof exe, "%sEggIsland.exe", base);
#else
    else snprintf(exe, sizeof exe, "%sEggIsland", base);
#endif
    const char *argv[] = { exe, NULL };
    return spawn(argv, 0, base) == 0;
}

void update_cleanup(void) {
    static char names[256][128];
    char p[1300], dir[1100], sub[1200];
    init_paths();
    int n = u_list(base, names, 256);
    for (int i = 0; i < n; i++)                        /* X.old next to X: left by an update */
        if (ends_with(names[i], ".old")) {
            snprintf(p, sizeof p, "%s%s", base, names[i]);
            p[strlen(p) - 4] = 0;
            if (u_exists(p)) { snprintf(p, sizeof p, "%s%s", base, names[i]); u_remove(p); }
        }
    snprintf(dir, sizeof dir, "%supdate", base);
    snprintf(sub, sizeof sub, "%s" SEP "EggIsland", dir);
    const char *dirs[2] = { sub, dir };
    for (int k = 0; k < 2; k++) {
        n = u_list(dirs[k], names, 256);
        for (int i = 0; i < n; i++) { snprintf(p, sizeof p, "%s" SEP "%s", dirs[k], names[i]); u_remove(p); }
        u_rmdir(dirs[k]);
    }
    if (appimage[0]) { snprintf(p, sizeof p, "%s.new", appimage); u_remove(p); }
}
