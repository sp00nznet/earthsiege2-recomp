/*
 * Earth Siege 2 - static recompilation host.
 *
 * A 32-bit host on pcrecomp's runtime/native32. The game is two executables
 * that ES.EXE ran in turn: VSHELL.EXE (the shell: menus, hangar, briefings)
 * and DBSIM.EXE (the sim: piloting a HERC). Each is lifted whole and built
 * into its own host from this file (ES2_EXE names the one): es2shell.exe and
 * es2sim.exe. Their Borland runtime (cw3220.dll, bwcc32.dll) and the sound
 * library (sos9503.dll) load natively.
 *
 * --play is ES.EXE: a loop that runs the shell or the sim as a child process
 * and takes the child's exit code as the next state (docs/bringup.md).
 *
 * The game reads its own switches from the command line (cw3220 asks
 * Windows for it), so every argument with a single dash is the game's: the
 * host leaves those alone, and the game ignores the host's "--" ones.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "native32.h"
#include "recomp_trace.h"
#include "present/present.h"
#include "present/present_int.h"   /* present_fit: scripted clicks in frame pixels */

#define EXE_BASE 0x00400000u
#define ARG(n) MEM32(g_esp + 4 + 4 * (n))
#define IS_SIM (ES2_EXE[0] == 'D')

static native32_module_t g_mods[] = { { ES2_EXE, EXE_BASE } };
static char g_game_dir[MAX_PATH];
static DWORD g_watchdog_s;
static void record_close(void);

/* The window: the shared presenter (pcrecomp runtime/present) on the game's
 * own window, one ini for both programs. The sim keeps F9 (left view), F11
 * and F12 (its preferences) for itself; F10, its right view, opens the
 * settings, whose first item sends it on. Fullscreen is also Alt+Enter. */
present_hooks present_title = {
    .name = "Earth Siege 2", .ini = "earthsiege2.ini", .section = "display", .scale = PRESENT_SHARP,
};

static void shim_MessageBoxA(void) {
    fprintf(stderr, "[messagebox] %s: %s\n", (char*)(uintptr_t)ARG(2), (char*)(uintptr_t)ARG(1));
    g_eax = IDOK;
    g_esp += 4 + 4 * 4;
}

static void shim_MessageBoxW(void) {
    fprintf(stderr, "[messagebox] %ls: %ls\n", (wchar_t*)(uintptr_t)ARG(2), (wchar_t*)(uintptr_t)ARG(1));
    recomp_dump_trace("messagebox");
    g_eax = IDOK;
    g_esp += 4 + 4 * 4;
}

/* The sim's own full-screen mode (its command 0x21C, the preferences' "full
 * screen") is DirectDraw at 640x480x8. sub_004666C4 sets its full-screen flag
 * [0x4D25E2] and then makes DirectDraw (sub_00466488). When that fails it
 * shows the window, posts WM_QUIT, and never clears the flag: the next palette
 * change (sub_00465BC0) goes to the DirectDraw palette it never made, the read
 * of 0 that --play hit after a click. Here the switch is the presenter's
 * borderless fullscreen instead: the flag goes back to 0, DirectDraw "fails",
 * its WM_QUIT is dropped, and the game goes on in its window. --classic: the
 * same, without the fullscreen (the 1996 mode needs a 256-colour display). */
#define SIM_FULLSCREEN 0x4D25E2u
static int g_classic;
static volatile LONG g_drop_quit;

static void sim_DirectDrawCreate(void) {
    if (MEM32(SIM_FULLSCREEN)) {
        MEM32(SIM_FULLSCREEN) = 0;
        InterlockedExchange(&g_drop_quit, 1);
        if (!g_classic) present_set_fullscreen(!g_present.fullscreen);
        fprintf(stderr, "[es2] the sim's full-screen switch: %s\n", g_classic ? "ignored (--classic)" : "the presenter's");
        MEM32(ARG(1)) = 0;
        g_eax = 0x887600FFu;           /* DDERR_GENERIC */
        g_esp += 4 + 3 * 4;
        return;
    }
    native32_shim("DirectDrawCreate")();
}

static void WINAPI sim_PostQuitMessage(int code) {
    if (InterlockedExchange(&g_drop_quit, 0)) return;
    PostQuitMessage(code);
}

static native32_shim_t g_shims[] = {
    { "DirectDrawCreate", sim_DirectDrawCreate },   /* the sim's only use of it; dropped for the shell below */
    { "MessageBoxA", shim_MessageBoxA },
    { "MessageBoxW", shim_MessageBoxW },
};

/* ---- diagnostics ---------------------------------------------------------- */

void recomp_not_lifted(uint32_t va) {
    fprintf(stderr, "\n[not-lifted] sub_%08X  (called from 0x%08X)\n", va, g_cur_func);
    recomp_dump_trace("not-lifted");
    native32_dump_icalls(8);
    fflush(stderr);
    TerminateProcess(GetCurrentProcess(), 0x102);   /* not 1..6: those are ES states */
}

recomp_func_t recomp_lookup_manual(uint32_t va) { (void)va; return NULL; }

static LONG CALLBACK crash(EXCEPTION_POINTERS* ep) {
    static volatile LONG once;
    EXCEPTION_RECORD* r = ep->ExceptionRecord;
    HMODULE hm;
    if ((r->ExceptionCode & 0xF0000000u) != 0xC0000000u) return EXCEPTION_CONTINUE_SEARCH;
    /* A fault inside a Windows DLL is its own business first (ddraw probes
     * with __try); only the host (lifted code) and code outside any module. */
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)r->ExceptionAddress, &hm) && hm != GetModuleHandleA(NULL))
        return EXCEPTION_CONTINUE_SEARCH;
    if (InterlockedExchange(&once, 1)) { Sleep(5000); TerminateProcess(GetCurrentProcess(), 0x103); }
    fprintf(stderr, "\n=== fault 0x%08lX at %p, thread %lu ===\n", r->ExceptionCode, r->ExceptionAddress,
            GetCurrentThreadId());
    if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters >= 2)
        fprintf(stderr, "  %s of 0x%08X\n", r->ExceptionInformation[0] == 0 ? "read" :
                r->ExceptionInformation[0] == 1 ? "write" : "execute", (uint32_t)r->ExceptionInformation[1]);
    fprintf(stderr, "  in lifted sub_%08X, last native call %s\n", g_cur_func, g_cur_import);
    fprintf(stderr, "  eax=%08X ecx=%08X edx=%08X ebx=%08X esp=%08X ebp=%08X esi=%08X edi=%08X\n",
            g_eax, g_ecx, g_edx, g_ebx, g_esp, g_ebp, g_esi, g_edi);
    native32_dump_icalls(12);
    recomp_trace_flush();
    TerminateProcess(GetCurrentProcess(), 0x103);
    return EXCEPTION_CONTINUE_SEARCH;
}

static DWORD WINAPI watchdog(LPVOID unused) {
    (void)unused;
    Sleep(g_watchdog_s * 1000);
    fprintf(stderr, "\n[watchdog] %lu s: in sub_%08X, last native call %s, %u indirect calls\n",
            g_watchdog_s, g_cur_func, g_cur_import, g_icall_count);
    native32_dump_icalls(8);
    recomp_trace_flush();
    fflush(stderr);
    record_close();
    TerminateProcess(GetCurrentProcess(), 0x104);
    return 0;
}

/* ---- --shot S FILE and --record FILE.mp4: the frames the game presents ---
 * Taken from the surface the game blits to its window (native32_on_present):
 * on the private desktop of --headless a GDI copy of the window is black. */
static DWORD g_shot_s[16];
static char g_shot_file[16][MAX_PATH];
static int g_shots;
static volatile LONG g_shot_due = -1;
static char g_record[MAX_PATH];
static FILE* g_rec;
static int g_rec_w, g_rec_h, g_rec_bits;

static BOOL CALLBACK find_window(HWND w, LPARAM out) {
    DWORD pid;
    GetWindowThreadProcessId(w, &pid);
    if (pid == GetCurrentProcessId() && IsWindowVisible(w)) { *(HWND*)out = w; return FALSE; }
    return TRUE;
}

static HWND game_window(void) {
    HWND w = NULL;
    EnumWindows(find_window, (LPARAM)&w);
    return w;
}

static void write_bmp(const char* file, int w, int h, const uint8_t* bgr, DWORD stride) {
    BITMAPINFOHEADER bh = { sizeof bh, w, h, 1, 24, BI_RGB };
    BITMAPFILEHEADER fh = { 0x4D42, sizeof fh + sizeof bh + stride * h, 0, 0, sizeof fh + sizeof bh };
    FILE* f = fopen(file, "wb");
    if (!f) return;
    fwrite(&fh, sizeof fh, 1, f);
    fwrite(&bh, sizeof bh, 1, f);
    fwrite(bgr, stride * h, 1, f);
    fclose(f);
    printf("[shot] %dx%d -> %s\n", w, h, file);
}

static void on_present(void* surf, int version) {
    LONG due = g_shot_due;
    if (due < 0 && !g_record[0]) return;
    typedef HRESULT (WINAPI *lock_t)(void*, RECT*, void*, DWORD, HANDLE);
    typedef HRESULT (WINAPI *unlock_t)(void*, void*);
    void** vt = *(void***)surf;
    uint8_t d[0x7C] = { 0 };                    /* DDSURFACEDESC (0x6C) or DDSURFACEDESC2 (0x7C) */
    *(DWORD*)d = version == 1 ? 0x6C : 0x7C;
    if (((lock_t)vt[25])(surf, NULL, d, 1 /* DDLOCK_WAIT */, NULL)) return;
    int w = *(int*)(d + 0x0C), h = *(int*)(d + 0x08), pitch = *(int*)(d + 0x10);
    int bits = (int)*(uint32_t*)(d + 0x54);
    uint32_t rmask = *(uint32_t*)(d + 0x58);
    const uint8_t* src = *(const uint8_t**)(d + 0x24);
    if (due >= 0) {
        DWORD stride = (w * 3 + 3) & ~3u;
        uint8_t* out = (uint8_t*)calloc(stride, h);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                uint8_t* o = out + (h - 1 - y) * stride + x * 3;
                if (bits == 16) {
                    uint16_t p = ((const uint16_t*)(src + y * pitch))[x];
                    int r5 = rmask == 0x7C00 ? (p >> 10) & 31 : p >> 11;
                    int g = rmask == 0x7C00 ? ((p >> 5) & 31) << 3 : ((p >> 5) & 63) << 2;
                    o[0] = (uint8_t)((p & 31) << 3); o[1] = (uint8_t)g; o[2] = (uint8_t)(r5 << 3);
                } else if (bits == 32) {
                    memcpy(o, src + y * pitch + x * 4, 3);
                }
            }
        write_bmp(g_shot_file[due], w, h, out, stride);
        free(out);
        InterlockedExchange(&g_shot_due, -1);
    }
    if (g_record[0] && (bits == 16 || bits == 32)) {
        if (!g_rec) {
            char cmd[MAX_PATH + 256];
            _snprintf(cmd, sizeof cmd - 1, "ffmpeg -hide_banner -loglevel error -y -f rawvideo -pix_fmt %s -s %dx%d "
                      "-use_wallclock_as_timestamps 1 -i - -vf format=yuv420p -fps_mode vfr \"%s\"",
                      bits == 32 ? "bgr0" : rmask == 0x7C00 ? "rgb555le" : "rgb565le", w, h, g_record);
            cmd[sizeof cmd - 1] = 0;
            g_rec = _popen(cmd, "wb");
            g_rec_w = w; g_rec_h = h; g_rec_bits = bits;
            if (!g_rec) { fprintf(stderr, "[record] cannot start ffmpeg\n"); g_record[0] = 0; }
        }
        if (g_rec && w == g_rec_w && h == g_rec_h && bits == g_rec_bits)
            for (int y = 0; y < h; y++) fwrite(src + y * pitch, (size_t)(w * bits / 8), 1, g_rec);
    }
    ((unlock_t)vt[32])(surf, NULL);
}

/* The shell draws with GDI: an 8-bit DIB section StretchBlt'd to the window
 * (no DirectDraw surface to hand to on_present). Frames for --shot and
 * --record are read from the source DIB and its colour table. */
static HBITMAP g_gdi_bmp;      /* the last DIB blitted to the window, and its colours */
static RGBQUAD g_gdi_pal[256];
static RECT g_gdi_src;         /* the part of it blitted (the sim's DIB is larger than its view) */

static uint32_t* screen_rgb(void);   /* the presenter's screen, or NULL */

/* --classic: the part of the last DIB blitted to the window, as BGRX. */
static uint32_t* dib_rgb(int* pw, int* ph) {
    DIBSECTION ds;
    if (!g_gdi_bmp || GetObjectA(g_gdi_bmp, sizeof ds, &ds) != sizeof ds || !ds.dsBm.bmBits) return NULL;
    int pitch = ds.dsBm.bmWidthBytes, x0 = 0, y0 = 0, w = ds.dsBm.bmWidth, h = ds.dsBm.bmHeight;
    if (g_gdi_src.right > g_gdi_src.left && g_gdi_src.right <= w && g_gdi_src.bottom <= h) {
        x0 = g_gdi_src.left; y0 = g_gdi_src.top;
        w = g_gdi_src.right - x0; h = g_gdi_src.bottom - y0;
    }
    /* ponytail: top-down, as both modules make it (biHeight -480; GetObject
     * reports it positive). Read the BITMAPINFO if another DIB turns up. */
    uint32_t* rgb = (uint32_t*)malloc((size_t)w * h * 4);
    if (!rgb) return NULL;
    for (int y = 0; y < h; y++) {
        const uint8_t* row = (const uint8_t*)ds.dsBm.bmBits + (size_t)(y0 + y) * pitch + x0;
        for (int x = 0; x < w; x++) rgb[y * w + x] = *(uint32_t*)&g_gdi_pal[row[x]];
    }
    *pw = w, *ph = h;
    return rgb;
}

static void gdi_frame(LONG due) {
    uint32_t* rgb;
    int w = 640, h = 480;
    if (due < 0 && !g_record[0]) return;
    if (!(rgb = screen_rgb()) && !(rgb = dib_rgb(&w, &h))) return;
    if (due >= 0) {
        DWORD stride = (w * 3 + 3) & ~3u;
        uint8_t* out = (uint8_t*)calloc(stride, h);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) memcpy(out + (h - 1 - y) * stride + x * 3, &rgb[y * w + x], 3);
        write_bmp(g_shot_file[due], w, h, out, stride);
        free(out);
        InterlockedExchange(&g_shot_due, -1);
    }
    if (g_record[0]) {
        if (!g_rec) {
            char cmd[MAX_PATH + 256];
            _snprintf(cmd, sizeof cmd - 1, "ffmpeg -hide_banner -loglevel error -y -f rawvideo -pix_fmt bgr0 -s %dx%d "
                      "-use_wallclock_as_timestamps 1 -i - -vf format=yuv420p -fps_mode vfr \"%s\"", w, h, g_record);
            cmd[sizeof cmd - 1] = 0;
            g_rec = _popen(cmd, "wb");
            g_rec_w = w; g_rec_h = h; g_rec_bits = 32;
            if (!g_rec) { fprintf(stderr, "[record] cannot start ffmpeg\n"); g_record[0] = 0; }
        }
        if (g_rec && w == g_rec_w && h == g_rec_h) fwrite(rgb, (size_t)w * h * 4, 1, g_rec);
    }
    free(rgb);
}

/* ---- CD music: MCI cdaudio from the disc's image ---------------------------
 * The music is the CD's audio tracks 2-7, which both programs play through
 * MCI's cdaudio device. With the disc's BIN/CUE at hand (the [music] cue
 * setting, else a .cue in the game folder or the one above it), cdaudio is
 * answered here: open, set, play, stop, pause, seek, status and close on the
 * tracks the CUE lists, played from the BIN through waveOut (raw CD audio is
 * 44.1 kHz 16-bit stereo, as it is). Without one, MCI's own (no disc). */
#define CD_ID 0xE502u                     /* our device's id */
static char g_bin[MAX_PATH];
static struct { DWORD start, len; } g_trk[100];   /* in sectors of 2352 bytes; [1] is the data track */
static int g_ntrk, g_cd_audio_from;       /* the first audio track */
static DWORD g_cd_fmt = MCI_FORMAT_MSF, g_cd_pos;   /* the time format; the position (sector) */
static HANDLE g_cd_thread;
static volatile LONG g_cd_stop, g_cd_playing;
static struct { DWORD to; HWND notify; } g_cd_play;

static int cue_load(const char* cue) {
    char line[512], dir[MAX_PATH], *sl;
    int t = 0;
    FILE* f = fopen(cue, "r");
    if (!f) return 0;
    strcpy(dir, cue);
    if ((sl = strrchr(dir, '\\')) || (sl = strrchr(dir, '/'))) sl[1] = 0; else dir[0] = 0;
    g_ntrk = g_cd_audio_from = 0;
    while (fgets(line, sizeof line, f)) {
        char name[MAX_PATH], type[32];
        int n, m, s, fr;
        if (sscanf(line, " FILE \"%259[^\"]\"", name) == 1) _snprintf(g_bin, sizeof g_bin - 1, "%s%s", dir, name);
        else if (sscanf(line, " TRACK %d %31s", &n, type) == 2 && n > 0 && n < 100) {
            t = n;
            if (!g_cd_audio_from && !_stricmp(type, "AUDIO")) g_cd_audio_from = n;
        } else if (t && sscanf(line, " INDEX 01 %d:%d:%d", &m, &s, &fr) == 3) {
            g_trk[t].start = (DWORD)((m * 60 + s) * 75 + fr);
            if (t > g_ntrk) g_ntrk = t;
        }
    }
    fclose(f);
    HANDLE h = CreateFileA(g_bin, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE || !g_cd_audio_from) {
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        g_ntrk = 0;
        return 0;
    }
    DWORD end = GetFileSize(h, NULL) / 2352;
    CloseHandle(h);
    for (int i = g_ntrk; i >= 1; i--) g_trk[i].len = (i == g_ntrk ? end : g_trk[i + 1].start) - g_trk[i].start;
    printf("[cd] %s: %d tracks, music from track %d\n", g_bin, g_ntrk, g_cd_audio_from);
    return 1;
}

static int cue_find(const char* dir) {
    char pat[MAX_PATH], path[MAX_PATH];
    WIN32_FIND_DATAA fd;
    int ok = 0;
    _snprintf(pat, sizeof pat - 1, "%s\\*.cue", dir);
    pat[MAX_PATH - 1] = 0;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        _snprintf(path, sizeof path - 1, "%s\\%s", dir, fd.cFileName);
        path[MAX_PATH - 1] = 0;
        ok = cue_load(path);
    } while (!ok && FindNextFileA(h, &fd));
    FindClose(h);
    return ok;
}

/* A position in the time format now, as a sector of the disc. */
static DWORD cd_sector(DWORD v) {
    if (g_cd_fmt == MCI_FORMAT_TMSF) {
        int t = MCI_TMSF_TRACK(v);
        if (t < 1 || t > g_ntrk) t = 1;
        return g_trk[t].start + (MCI_TMSF_MINUTE(v) * 60 + MCI_TMSF_SECOND(v)) * 75 + MCI_TMSF_FRAME(v);
    }
    if (g_cd_fmt == MCI_FORMAT_MILLISECONDS) return v * 75 / 1000;
    return (MCI_MSF_MINUTE(v) * 60 + MCI_MSF_SECOND(v)) * 75 + MCI_MSF_FRAME(v);
}

static int cd_track(DWORD sector) {
    for (int t = g_ntrk; t > 1; t--) if (sector >= g_trk[t].start) return t;
    return 1;
}

/* A sector, or with len a length, in the time format now. */
static DWORD cd_value(DWORD sector, int len) {
    if (g_cd_fmt == MCI_FORMAT_MILLISECONDS) return sector * 1000 / 75;
    if (g_cd_fmt == MCI_FORMAT_TMSF && !len) {
        int t = cd_track(sector);
        DWORD o = sector - g_trk[t].start;
        return MCI_MAKE_TMSF(t, o / 4500, o / 75 % 60, o % 75);
    }
    return MCI_MAKE_MSF(sector / 4500, sector / 75 % 60, sector % 75);
}

/* Plays g_cd_pos to g_cd_play.to, a third of a second a buffer. */
static DWORD WINAPI cd_thread(LPVOID unused) {
    WAVEFORMATEX wf = { WAVE_FORMAT_PCM, 2, 44100, 44100 * 4, 4, 16, 0 };
    static char buf[4][2352 * 25];
    WAVEHDR hdr[4];
    HWAVEOUT wo;
    int done = 0;
    HANDLE ev = CreateEventA(NULL, FALSE, FALSE, NULL);
    FILE* f = fopen(g_bin, "rb");
    (void)unused;
    if (!f || waveOutOpen(&wo, WAVE_MAPPER, &wf, (DWORD_PTR)ev, 0, CALLBACK_EVENT)) {
        printf("[cd] cannot play: %s\n", f ? "no wave output" : "cannot read the BIN");
        if (f) fclose(f);
        CloseHandle(ev);
        InterlockedExchange(&g_cd_playing, 0);
        return 0;
    }
    memset(hdr, 0, sizeof hdr);
    for (int i = 0; i < 4; i++) hdr[i].dwFlags = WHDR_DONE;
    while (!g_cd_stop) {
        int busy = 0;
        for (int i = 0; i < 4 && !g_cd_stop; i++) {
            if (!(hdr[i].dwFlags & WHDR_DONE)) { busy = 1; continue; }
            if (hdr[i].dwFlags & WHDR_PREPARED) waveOutUnprepareHeader(wo, &hdr[i], sizeof hdr[i]);
            DWORD n = g_cd_play.to > g_cd_pos ? g_cd_play.to - g_cd_pos : 0;
            if (n > 25) n = 25;
            if (!n) continue;
            _fseeki64(f, (long long)g_cd_pos * 2352, SEEK_SET);
            if (!(n = (DWORD)fread(buf[i], 2352, n, f))) { g_cd_pos = g_cd_play.to; continue; }
            g_cd_pos += n;
            hdr[i].lpData = buf[i], hdr[i].dwBufferLength = n * 2352, hdr[i].dwFlags = 0;
            waveOutPrepareHeader(wo, &hdr[i], sizeof hdr[i]);
            waveOutWrite(wo, &hdr[i], sizeof hdr[i]);
            busy = 1;
        }
        if (!busy) { done = 1; break; }
        WaitForSingleObject(ev, 100);
    }
    printf("[cd] %s at sector %lu\n", done ? "track done" : "stopped", (unsigned long)g_cd_pos);
    waveOutReset(wo);
    for (int i = 0; i < 4; i++) if (hdr[i].dwFlags & WHDR_PREPARED) waveOutUnprepareHeader(wo, &hdr[i], sizeof hdr[i]);
    waveOutClose(wo);
    fclose(f);
    CloseHandle(ev);
    InterlockedExchange(&g_cd_playing, 0);
    if (done && g_cd_play.notify) PostMessageA(g_cd_play.notify, MM_MCINOTIFY, MCI_NOTIFY_SUCCESSFUL, CD_ID);
    return 0;
}

/* Stops playing; a play waiting to notify is told it was aborted. */
static void cd_stop(void) {
    if (g_cd_playing && g_cd_play.notify) PostMessageA(g_cd_play.notify, MM_MCINOTIFY, MCI_NOTIFY_ABORTED, CD_ID);
    g_cd_play.notify = NULL;
    if (!g_cd_thread) return;
    InterlockedExchange(&g_cd_stop, 1);
    WaitForSingleObject(g_cd_thread, 2000);
    CloseHandle(g_cd_thread);
    g_cd_thread = NULL;
    InterlockedExchange(&g_cd_stop, 0);
    InterlockedExchange(&g_cd_playing, 0);
}

static MCIERROR WINAPI my_mciSendCommandA(MCIDEVICEID id, UINT msg, DWORD_PTR flags, DWORD_PTR param) {
    if (msg == MCI_OPEN && g_ntrk && (flags & MCI_OPEN_TYPE) && param) {
        MCI_OPEN_PARMSA* p = (MCI_OPEN_PARMSA*)param;
        int cd = flags & MCI_OPEN_TYPE_ID ? LOWORD((DWORD_PTR)p->lpstrDeviceType) == MCI_DEVTYPE_CD_AUDIO
                                          : p->lpstrDeviceType && !_stricmp(p->lpstrDeviceType, "cdaudio");
        if (cd) {
            p->wDeviceID = CD_ID;
            printf("[cd] open\n");
            return 0;
        }
    }
    if (id != CD_ID) return mciSendCommandA(id, msg, flags, param);
    MCI_GENERIC_PARMS* g = (MCI_GENERIC_PARMS*)param;
    HWND cb = g && (flags & MCI_NOTIFY) ? (HWND)(UINT_PTR)LOWORD(g->dwCallback) : NULL;
    switch (msg) {
    case MCI_SET:
        if ((flags & MCI_SET_TIME_FORMAT) && param) g_cd_fmt = ((MCI_SET_PARMS*)param)->dwTimeFormat;
        break;
    case MCI_PLAY: case MCI_RESUME: {
        MCI_PLAY_PARMS* p = (MCI_PLAY_PARMS*)param;
        DWORD from = msg == MCI_PLAY && p && (flags & MCI_FROM) ? cd_sector(p->dwFrom) : g_cd_pos;
        DWORD to = msg == MCI_PLAY && p && (flags & MCI_TO) ? cd_sector(p->dwTo) : g_trk[g_ntrk].start + g_trk[g_ntrk].len;
        cd_stop();
        if (from < g_trk[g_cd_audio_from].start) from = g_trk[g_cd_audio_from].start;
        g_cd_pos = from, g_cd_play.to = to, g_cd_play.notify = cb;
        printf("[cd] play track %d (sectors %lu-%lu)\n", cd_track(from), (unsigned long)from, (unsigned long)to);
        InterlockedExchange(&g_cd_playing, 1);
        g_cd_thread = CreateThread(NULL, 0, cd_thread, NULL, 0, NULL);
        return 0;
    }
    case MCI_STOP: case MCI_PAUSE: case MCI_CLOSE:
        cd_stop();
        if (msg == MCI_CLOSE) printf("[cd] close\n");
        break;
    case MCI_SEEK:
        cd_stop();
        if (param && (flags & MCI_TO)) g_cd_pos = cd_sector(((MCI_SEEK_PARMS*)param)->dwTo);
        else g_cd_pos = flags & MCI_SEEK_TO_END ? g_trk[g_ntrk].start + g_trk[g_ntrk].len : g_trk[1].start;
        break;
    case MCI_STATUS: {
        MCI_STATUS_PARMS* p = (MCI_STATUS_PARMS*)param;
        int t = (flags & MCI_TRACK) && p ? (int)p->dwTrack : 0;
        if (!p || !(flags & MCI_STATUS_ITEM) || t < 0 || t > g_ntrk) return MCIERR_OUTOFRANGE;
        switch (p->dwItem) {
        case MCI_STATUS_NUMBER_OF_TRACKS: p->dwReturn = g_ntrk; break;
        case MCI_STATUS_LENGTH: p->dwReturn = cd_value(t ? g_trk[t].len : g_trk[g_ntrk].start + g_trk[g_ntrk].len, 1); break;
        case MCI_STATUS_POSITION: p->dwReturn = cd_value(t ? g_trk[t].start : g_cd_pos, 0); break;
        case MCI_STATUS_MODE: p->dwReturn = g_cd_playing ? MCI_MODE_PLAY : MCI_MODE_STOP; break;
        case MCI_STATUS_MEDIA_PRESENT: case MCI_STATUS_READY: p->dwReturn = TRUE; break;
        case MCI_STATUS_TIME_FORMAT: p->dwReturn = g_cd_fmt; break;
        case MCI_STATUS_CURRENT_TRACK: p->dwReturn = cd_track(g_cd_pos); break;
        case MCI_CDA_STATUS_TYPE_TRACK: p->dwReturn = t >= g_cd_audio_from ? MCI_CDA_TRACK_AUDIO : MCI_CDA_TRACK_OTHER; break;
        default:
            printf("[cd] status item %lu\n", (unsigned long)p->dwItem);
            return MCIERR_UNSUPPORTED_FUNCTION;
        }
        break;
    }
    default:
        printf("[cd] command 0x%X\n", msg);
        break;
    }
    if (cb) PostMessageA(cb, MM_MCINOTIFY, MCI_NOTIFY_SUCCESSFUL, CD_ID);
    return 0;
}

/* --skip-movies: every `play <alias> ... notify` the shell sends MCI ends at
 * once (MM_MCINOTIFY, successful) without playing. The Indeo 3 movies have
 * no decoder on current Windows anyway, and the intro runs 87 s. */
static int g_skip_movies;

static MCIERROR WINAPI my_mciSendStringA(LPCSTR cmd, LPSTR ret, UINT n, HWND cb) {
    if (g_skip_movies && !_strnicmp(cmd, "play ", 5) && strstr(cmd, "notify")) {
        char alias[64] = "";
        sscanf(cmd + 5, "%63s", alias);
        printf("[movie] skipped: %s\n", cmd);
        PostMessageA(cb, MM_MCINOTIFY, MCI_NOTIFY_SUCCESSFUL, (LPARAM)mciGetDeviceIDA(alias));
        return 0;
    }
    return mciSendStringA(cmd, ret, n, cb);
}

/* The shell blits only on WM_PAINT, so a shot reads the last frame. */
static void on_gdi_present(HDC src, int sx, int sy, int sw, int sh) {
    SetRect(&g_gdi_src, sx, sy, sx + sw, sy + sh);
    HBITMAP b = (HBITMAP)GetCurrentObject(src, OBJ_BITMAP);
    DIBSECTION ds;
    if (GetObjectA(b, sizeof ds, &ds) != sizeof ds || ds.dsBm.bmBitsPixel != 8) return;
    GetDIBColorTable(src, 0, 256, g_gdi_pal);
    g_gdi_bmp = b;
    gdi_frame(-1);
}

/* ---- the window: the presenter's --------------------------------------
 * Both programs draw a frame into an 8-bit DIB section and blit it to their
 * window. That blit goes to the presenter instead (present_show): the part
 * of the DIB blitted, coloured by the DIB's colour table, scaled into the
 * window. The game sees a window of the frame's size at the screen's
 * origin, and the pointer where its last mouse message was (in frame
 * pixels: the presenter maps them). --classic: none of it. */
static HWND g_wnd;                 /* the game's window */
static WNDPROC g_game_proc;
static int g_fw = 640, g_fh = 480; /* the frame's size */
static uint32_t g_show_pal[256];
/* The cursor the game sees. --classic: GetCursorPos fails on --headless's
 * private desktop (nothing has the input), so there it answers the last
 * --click's point, and SetCursorPos moves it. */
static POINT g_cursor = { 320, 240 };
static int g_cursor_client = 1;    /* g_cursor is in client coordinates */

static int ours(HWND h) { return !g_classic && h && h == g_wnd; }

static LRESULT CALLBACK game_side(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    if (m >= WM_MOUSEFIRST && m <= WM_MOUSELAST && m != WM_MOUSEWHEEL)
        g_cursor.x = (short)LOWORD(lp), g_cursor.y = (short)HIWORD(lp);
    if (m == WM_SIZE) lp = MAKELPARAM(g_fw, g_fh);
    if (m == WM_WINDOWPOSCHANGING) return DefWindowProcA(h, m, wp, lp);   /* the game's limits on its window */
    return CallWindowProcA(g_game_proc, h, m, wp, lp);
}

/* The settings menu's "F10: right view", straight to the game's procedure
 * (posted, the presenter would take F10 again). */
static void game_key(int sc, int down) {
    UINT vk = MapVirtualKeyA((UINT)sc & 0xFF, 1 /* MAPVK_VSC_TO_VK */);
    if (g_game_proc && vk)
        CallWindowProcA(g_game_proc, g_wnd, down ? WM_KEYDOWN : WM_KEYUP, vk,
                        1 | (LPARAM)(sc & 0xFF) << 16 | (down ? 0 : 0xC0000000));
}

/* The window's picture: an 8-bit screen of the game's size. A blit of an
 * 8-bit DIB section to the window lands there at its destination, nearest
 * neighbour when stretched and clipped to both (the shell blits 641x481 of
 * its 640x480 DIB, and clears the window by stretching 10x10 of it), and the
 * screen is shown, coloured by that DIB's colour table. 0: not that case, GDI
 * does it. */
static uint8_t g_screen[640 * 480];

static uint32_t* screen_rgb(void) {
    uint32_t* rgb;
    if (g_classic || !g_game_proc || !(rgb = (uint32_t*)malloc(sizeof g_screen * 4))) return NULL;
    for (int i = 0; i < (int)sizeof g_screen; i++) rgb[i] = g_show_pal[g_screen[i]];
    return rgb;
}

static int screen_show(HDC d, int dx, int dy, int dw, int dh, HDC s, int sx, int sy, int sw, int sh) {
    DIBSECTION ds;
    RGBQUAD q[256];
    HBITMAP b;
    if (g_classic || !g_wnd || !s || dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0 || WindowFromDC(d) != g_wnd) return 0;
    b = (HBITMAP)GetCurrentObject(s, OBJ_BITMAP);
    if (!b || GetObjectA(b, sizeof ds, &ds) != sizeof ds || ds.dsBm.bmBitsPixel != 8 || !ds.dsBm.bmBits) return 0;
    UINT n = GetDIBColorTable(s, 0, 256, q);
    for (UINT i = 0; i < n; i++) g_show_pal[i] = (uint32_t)q[i].rgbRed << 16 | q[i].rgbGreen << 8 | q[i].rgbBlue;
    GdiFlush();
    /* ponytail: top-down, as both programs make it (see gdi_frame) */
    const uint8_t* bits = (const uint8_t*)ds.dsBm.bmBits;
    for (int y = 0; y < dh; y++) {
        int ty = dy + y, fy = sy + (int)((long long)y * sh / dh);
        if (ty < 0 || ty >= g_fh || fy < 0 || fy >= ds.dsBm.bmHeight) continue;
        const uint8_t* row = bits + (size_t)fy * ds.dsBm.bmWidthBytes;
        for (int x = 0; x < dw; x++) {
            int tx = dx + x, fx = sx + (int)((long long)x * sw / dw);
            if (tx >= 0 && tx < g_fw && fx >= 0 && fx < ds.dsBm.bmWidth) g_screen[ty * g_fw + tx] = row[fx];
        }
    }
    present_frame f = { g_screen, g_fw, g_fh, 8, g_fw, g_show_pal, 0, 0 };
    int first = !g_game_proc;
    present_show(g_wnd, &f);
    if (first) {
        g_game_proc = (WNDPROC)present_swap_game_proc((void*)game_side);
        /* Placed again now the game can't refuse it: its last place, else 85%
         * of the work area's height at 4:3. */
        int x, y, w, h;
        RECT wa;
        if (present_saved_place(&x, &y, &w, &h)) SetWindowPos(g_wnd, NULL, x, y, w, h, SWP_NOZORDER);
        else if (!g_present.fullscreen && SystemParametersInfoA(SPI_GETWORKAREA, 0, &wa, 0)) {
            h = (wa.bottom - wa.top) * 85 / 100;
            present_resize(h * 4 / 3, h);
        }
    }
    return 1;
}

static BOOL WINAPI my_StretchBlt(HDC d, int x, int y, int w, int h, HDC s, int sx, int sy, int sw, int sh, DWORD rop) {
    BOOL r = rop == SRCCOPY && screen_show(d, x, y, w, h, s, sx, sy, sw, sh) ? TRUE : StretchBlt(d, x, y, w, h, s, sx, sy, sw, sh, rop);
    on_gdi_present(s, sx, sy, sw, sh);
    return r;
}

static BOOL WINAPI my_BitBlt(HDC d, int x, int y, int w, int h, HDC s, int sx, int sy, DWORD rop) {
    BOOL r = rop == SRCCOPY && screen_show(d, x, y, w, h, s, sx, sy, w, h) ? TRUE : BitBlt(d, x, y, w, h, s, sx, sy, rop);
    if (s) on_gdi_present(s, sx, sy, w, h);
    return r;
}

static HWND WINAPI my_CreateWindowExA(DWORD ex, LPCSTR cls, LPCSTR name, DWORD st, int x, int y, int w, int h,
                                      HWND parent, HMENU menu, HINSTANCE hi, LPVOID p) {
    if (!g_classic) present_dpi_aware();
    HWND r = CreateWindowExA(ex, cls, name, st, x, y, w, h, parent, menu, hi, p);
    if (r && !parent && !g_wnd) g_wnd = r;
    return r;
}

static BOOL WINAPI my_PeekMessageA(LPMSG m, HWND h, UINT lo, UINT hi, UINT flags) {
    for (;;) {
        BOOL r = PeekMessageA(m, h, lo, hi, flags);
        /* F9-F12, Alt+Enter and the bars' right-click are the presenter's */
        if (r && (flags & PM_REMOVE) && !g_classic && present_takes_message(m)) {
            TranslateMessage(m);
            DispatchMessageA(m);
            continue;
        }
        return r;
    }
}

/* The game's window and screen, as it saw them: the frame's size, at 0,0. */
static BOOL WINAPI my_GetClientRect(HWND h, LPRECT r) {
    if (ours(h)) { SetRect(r, 0, 0, g_fw, g_fh); return TRUE; }
    return GetClientRect(h, r);
}

static BOOL WINAPI my_GetWindowRect(HWND h, LPRECT r) {
    if (ours(h)) { SetRect(r, 0, 0, g_fw, g_fh); return TRUE; }
    return GetWindowRect(h, r);
}

static BOOL WINAPI my_MoveWindow(HWND h, int x, int y, int w, int hh, BOOL rp) {
    return ours(h) ? TRUE : MoveWindow(h, x, y, w, hh, rp);
}

static BOOL WINAPI my_SetWindowPos(HWND h, HWND after, int x, int y, int w, int hh, UINT f) {
    return ours(h) ? TRUE : SetWindowPos(h, after, x, y, w, hh, f);
}

static BOOL WINAPI my_ClientToScreen(HWND h, LPPOINT p) { return ours(h) ? TRUE : ClientToScreen(h, p); }
static BOOL WINAPI my_ScreenToClient(HWND h, LPPOINT p) { return ours(h) ? TRUE : ScreenToClient(h, p); }
static BOOL WINAPI my_ClipCursor(const RECT* r) { (void)r; return TRUE; }   /* the presenter's mouse */

static int WINAPI my_GetSystemMetrics(int i) {
    if (!g_classic && (i == SM_CXSCREEN || i == SM_CYSCREEN)) return i == SM_CXSCREEN ? g_fw : g_fh;
    return GetSystemMetrics(i);
}

/* ponytail: a 200 ms grace for the frame in flight, not a lock. */
static void record_close(void) {
    if (!g_rec) return;
    g_record[0] = 0;
    Sleep(200);
    _pclose(g_rec);
    g_rec = NULL;
}

static DWORD WINAPI shot_thread(LPVOID unused) {
    (void)unused;
    DWORD t0 = GetTickCount();
    for (int i = 0; i < g_shots; i++) {
        DWORD at = t0 + g_shot_s[i] * 1000, now = GetTickCount();
        if (at > now) Sleep(at - now);
        if (g_gdi_bmp) { gdi_frame(i); continue; }
        InterlockedExchange(&g_shot_due, i);
        for (int k = 0; k < 150 && g_shot_due >= 0; k++) Sleep(20);
        if (InterlockedExchange(&g_shot_due, -1) >= 0) printf("[shot] no frame presented in 3 s\n");
    }
    return 0;
}

/* ---- the pad: the game's joystick ------------------------------------------
 * Both programs use winmm's joystick (the shell asks whether there is one,
 * the sim reads joyGetPosEx), so the first Xbox pad is that joystick. The
 * sim turns the HERC with the stick's X and sets its speed with Y (forward,
 * 0, is full ahead), and its button 1 fires. Here the left stick turns (X)
 * and its up and down move a throttle (Y, which stays where it is left, as a
 * throttle lever does; LB is all stop); the right stick twists and tilts the
 * torso with the game's own keys (J, K, I, M). Buttons 1-10 are A, B, X, Y,
 * LB, RB, the triggers, Back and Start; the sim's F11 screen assigns them.
 * With no pad (or the window behind) there is no joystick, as with a
 * scripted run or --no-pad; --classic leaves winmm's.
 * --fake-pad LX,LY,RX,RY,BUTTONS holds a pad in that state (for tests). */
extern int present_pad_on;         /* the presenter's: --no-pad */
static float g_throttle;           /* -1 full reverse .. 1 full ahead */
static int g_scripted;
static int g_fake;
static present_pad g_fake_pad;

static int pad_now(present_pad* p) {
    if (g_fake) { *p = g_fake_pad; return 1; }
    return !g_classic && !g_scripted && present_pad_on && present_pad_read(p);
}

static DWORD axis(float v) { return (DWORD)((v < -1 ? -1 : v > 1 ? 1 : v) * 32767.5f + 32767.5f); }

/* The right stick as the torso keys, pressed and let go as it moves. */
static void torso_keys(const present_pad* p) {
    static const struct { WORD vk; int axis, sign; } k[4] = { { 'J', 0, -1 }, { 'K', 0, 1 }, { 'I', 1, -1 }, { 'M', 1, 1 } };
    static int held[4];
    for (int i = 0; i < 4; i++) {
        float v = (k[i].axis ? p->ry : p->rx) * k[i].sign;
        int on = v > 0.5f;
        if (on == held[i] || !g_wnd) continue;
        held[i] = on;
        LPARAM lp = 1 | (LPARAM)MapVirtualKeyA(k[i].vk, 0) << 16 | (on ? 0 : 0xC0000000);
        PostMessageA(g_wnd, on ? WM_KEYDOWN : WM_KEYUP, k[i].vk, lp);
    }
}

static UINT WINAPI my_joyGetNumDevs(void) { return 16; }

static MMRESULT WINAPI my_joyGetDevCapsA(UINT_PTR id, LPJOYCAPSA c, UINT size) {
    present_pad p;
    if (id != 0 || !c || size < sizeof *c || !pad_now(&p)) return JOYERR_UNPLUGGED;
    memset(c, 0, sizeof *c);
    c->wMid = 0x045E, c->wPid = 0x028E;   /* Microsoft, Xbox 360 controller */
    strcpy(c->szPname, "Xbox controller");
    c->wXmax = c->wYmax = c->wZmax = c->wRmax = c->wUmax = c->wVmax = 65535;
    c->wNumButtons = 10, c->wMaxButtons = 32, c->wNumAxes = 2, c->wMaxAxes = 6;
    c->wPeriodMin = 10, c->wPeriodMax = 1000;
    return JOYERR_NOERROR;
}

static MMRESULT WINAPI my_joyGetPosEx(UINT id, LPJOYINFOEX j) {
    static const unsigned bit[] = { PRESENT_PAD_A, PRESENT_PAD_B, PRESENT_PAD_X, PRESENT_PAD_Y, PRESENT_PAD_LB,
                                    PRESENT_PAD_RB, 0, 0, PRESENT_PAD_BACK, PRESENT_PAD_START };
    static DWORD last;
    present_pad p;
    if (id != 0 || !j || !pad_now(&p)) return JOYERR_UNPLUGGED;
    { static int said; if (!said++) fprintf(stderr, "[pad] the game reads the joystick\n"); }
    DWORD now = GetTickCount();
    float dt = last && now - last < 200 ? (now - last) / 1000.0f : 0;
    last = now;
    if (p.ly > 0.2f || p.ly < -0.2f) g_throttle -= p.ly * dt;   /* y is down: up is ahead, full in a second */
    g_throttle = g_throttle > 1 ? 1 : g_throttle < -1 ? -1 : g_throttle;
    if (p.buttons & PRESENT_PAD_LB) g_throttle = 0;
    j->dwXpos = axis(p.lx), j->dwYpos = axis(-g_throttle);
    j->dwZpos = j->dwRpos = j->dwUpos = j->dwVpos = 32767;
    j->dwButtons = 0;
    for (int i = 0; i < 10; i++) if (p.buttons & bit[i]) j->dwButtons |= 1u << i;
    if (p.lt > 0.5f) j->dwButtons |= 1u << 6;
    if (p.rt > 0.5f) j->dwButtons |= 1u << 7;
    j->dwButtonNumber = 0;
    for (DWORD b = j->dwButtons; b; b &= b - 1) j->dwButtonNumber++;
    j->dwPOV = JOY_POVCENTERED;
    torso_keys(&p);
    return JOYERR_NOERROR;
}

static MMRESULT WINAPI my_joyGetPos(UINT id, LPJOYINFO j) {
    JOYINFOEX x = { sizeof x, JOY_RETURNALL };
    MMRESULT r = my_joyGetPosEx(id, &x);
    if (r == JOYERR_NOERROR && j) j->wXpos = x.dwXpos, j->wYpos = x.dwYpos, j->wZpos = x.dwZpos, j->wButtons = x.dwButtons & 15;
    return r;
}
/* ---- --key VK@S and --click X,Y@S: input posted to the game window --------
 * Posted, not SendInput: under --headless the window is on a desktop of its
 * own, and SendInput would type into the user's session. */
static struct { int x, y; WORD vk; DWORD at, hold; } g_input[64];
static volatile BYTE g_keydown[256];   /* --key state, for GetKeyState under --headless */
static int g_ninput;
static HWND game_window(void);

static BOOL WINAPI my_GetCursorPos(POINT* p) {
    *p = g_cursor;
    if (g_classic && g_cursor_client) ClientToScreen(game_window(), p);
    return TRUE;
}

static SHORT WINAPI my_GetKeyState(int vk) {
    return g_keydown[vk & 0xFF] ? (SHORT)0x8000 : GetKeyState(vk);
}

static BOOL WINAPI my_SetCursorPos(int x, int y) {
    g_cursor.x = x; g_cursor.y = y; g_cursor_client = !g_classic;
    return TRUE;
}

/* A frame pixel as the window's client pixel, which the presenter maps back
 * (to_frame rounds down, so this rounds up). */
static LPARAM client_lp(HWND w, int x, int y) {
    RECT cr;
    present_rect r;
    present_frame f = { g_show_pal, g_fw, g_fh, 8, 0, g_show_pal, 0, 0 };
    if (g_classic || !g_game_proc || !GetClientRect(w, &cr)) return MAKELPARAM(x, y);
    present_fit(cr.right, cr.bottom, &f, g_present.scale, &r);
    int dw = r.right - r.left, dh = r.bottom - r.top;
    return MAKELPARAM(r.left + (x * dw + g_fw - 1) / g_fw, r.top + (y * dh + g_fh - 1) / g_fh);
}


static DWORD WINAPI input_thread(LPVOID unused) {
    (void)unused;
    DWORD t0 = GetTickCount();
    for (int i = 0; i < g_ninput; i++) {
        DWORD at = t0 + g_input[i].at, now = GetTickCount();
        if (at > now) Sleep(at - now);
        HWND w = g_wnd ? g_wnd : game_window();
        if (!w) { printf("[input] no window\n"); continue; }
        /* Both ways in: the game's menus and park read DirectInput (native32's
         * synthetic devices under --headless), its text boxes WM_CHAR. The
         * mouse is relative, so a click first pins it to the top-left corner
         * and then moves it by X,Y; the game's cursor follows its deltas. */
        if (g_input[i].vk) {
            UINT sc = MapVirtualKeyA(g_input[i].vk, 0);
            LPARAM lp = 1 | ((LPARAM)sc << 16);
            native32_input_key((int)sc, 1);
            g_keydown[g_input[i].vk & 0xFF] = 1;
            PostMessageA(w, WM_KEYDOWN, g_input[i].vk, lp);
            Sleep(g_input[i].hold);
            g_keydown[g_input[i].vk & 0xFF] = 0;
            native32_input_key((int)sc, 0);
            PostMessageA(w, WM_KEYUP, g_input[i].vk, lp | 0xC0000000);
            printf("[key] 0x%02X at %lu ms\n", g_input[i].vk, GetTickCount() - t0);
        } else {
            native32_input_mouse(-4000, -4000, 0);
            Sleep(150);
            native32_input_mouse(g_input[i].x, g_input[i].y, 0);
            g_cursor.x = g_input[i].x; g_cursor.y = g_input[i].y; g_cursor_client = 1;
            LPARAM xy = client_lp(w, g_input[i].x, g_input[i].y);
            PostMessageA(w, WM_MOUSEMOVE, 0, xy);
            Sleep(250);
            native32_input_button(0, 1);
            PostMessageA(w, WM_LBUTTONDOWN, MK_LBUTTON, xy);
            Sleep(200);
            native32_input_button(0, 0);
            PostMessageA(w, WM_LBUTTONUP, 0, xy);
            printf("[click] %d,%d at %lu ms\n", g_input[i].x, g_input[i].y, GetTickCount() - t0);
        }
    }
    return 0;
}

static int add_input(const char* spec, int click) {
    const char* at = strchr(spec, '@');
    if (!at || g_ninput >= 64) return 0;
    if (click) {
        if (sscanf(spec, "%d,%d", &g_input[g_ninput].x, &g_input[g_ninput].y) != 2) return 0;
    } else {
        g_input[g_ninput].vk = (WORD)strtoul(spec, NULL, 0);
    }
    {   /* VK@S+HOLD: held HOLD seconds (default 0.15) */
        const char* plus = strchr(at, '+');
        g_input[g_ninput].hold = plus ? (DWORD)(atof(plus + 1) * 1000) : 150;
    }
    g_input[g_ninput++].at = (DWORD)(atof(at + 1) * 1000);
    return 1;
}

/* ---- --play: ES.EXE's loop ----------------------------------------------
 * ES.EXE kept a state, 1 at start, ran a child for it and took the child's
 * exit code as the next state until it was 0: states 1, 3, 4 and 6 run
 * `vshell dummy -eggplant -X<state>`, 2 and 5 run `dbsim dummy -eggplant
 * -X<state> -R<n>` (n counts sim runs; 5 adds -D). The children here are
 * es2shell.exe and es2sim.exe beside this one, with this process's own host
 * options passed on after the game's (the game keeps only its first few
 * arguments); under --headless they inherit its private desktop. */
static int play(int argc, char** argv) {
    char dir[MAX_PATH], *slash, opts[2048] = "";
    int state = 1, runs = 0;
    /* The children die with this process (a killed test run left them
     * looping, and a second shell refuses to start beside the first). */
    HANDLE job = CreateJobObjectA(NULL, NULL);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION lim = { 0 };
    lim.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &lim, sizeof lim);
    GetModuleFileNameA(NULL, dir, MAX_PATH);
    if ((slash = strrchr(dir, '\\'))) *slash = 0;
    for (int i = 1; i < argc; i++)
        if (strcmp(argv[i], "--play") && strcmp(argv[i], "--headless") && strlen(opts) + strlen(argv[i]) + 4 < sizeof opts)
            strcat(strcat(strcat(opts, strchr(argv[i], ' ') ? " \"" : " "), argv[i]), strchr(argv[i], ' ') ? "\"" : "");
    SetEnvironmentVariableA("ES2_OPTS", opts);
    while (state > 0 && state <= 6) {
        int sim = state == 2 || state == 5;
        char cmd[4096];
        STARTUPINFOA si = { sizeof si };
        PROCESS_INFORMATION pi;
        DWORD rc = 0;
        if (sim)
            _snprintf(cmd, sizeof cmd - 1, "\"%s\\es2sim.exe\" dummy -eggplant -X%d -R%d%s --run",
                      dir, state, runs++, state == 5 ? " -D" : "");
        else
            _snprintf(cmd, sizeof cmd - 1, "\"%s\\es2shell.exe\" dummy -eggplant -X%d --run", dir, state);
        cmd[sizeof cmd - 1] = 0;
        printf("[play] state %d: %s (ES2_OPTS=%s)\n", state, cmd, opts);
        if (!CreateProcessA(NULL, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)) {
            fprintf(stderr, "[play] cannot start %s\n", cmd);
            return 1;
        }
        AssignProcessToJobObject(job, pi.hProcess);
        WaitForSingleObject(pi.hProcess, INFINITE);
        GetExitCodeProcess(pi.hProcess, &rc);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        state = (int)rc;
    }
    printf("[play] done (state %d)\n", state);
    return 0;
}

static int host_main(int argc, char** argv) {
    const char* game = "game";
    int run = 0;
    setvbuf(stderr, NULL, _IONBF, 0);
    setvbuf(stdout, NULL, _IONBF, 0);
    /* Silent test runs: --mute, and --headless unless PCRECOMP_MUTE says
     * otherwise (native32_init mutes the audio session; PCRECOMP_MUTE=0
     * restores it). Set before the relaunches, which inherit it. */
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--mute") ||
            (!strcmp(argv[i], "--headless") && !GetEnvironmentVariableA("PCRECOMP_MUTE", NULL, 0)))
            SetEnvironmentVariableA("PCRECOMP_MUTE", "1");
    for (int i = 1; i < argc; i++) {
        int rc;
        if (!strcmp(argv[i], "--headless") && (rc = native32_headless()) >= 0) return rc;
    }
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--play")) return play(argc, argv);
    present_load_settings();
    if (IS_SIM) {   /* F9 left view, F11 and F12 its preferences; F10 is its right view */
        present_title.game_keys = PRESENT_KEY_F9 | PRESENT_KEY_F11 | PRESENT_KEY_F12;
        present_title.menu_key = 0x44;
        present_title.menu_label = "Right view\tF10";
        present_title.key = game_key;
    }
    for (int i = 1; i < argc; i++) {
        int n = recomp_trace_arg(argc, argv, i);
        if (n) { i += n - 1; continue; }
        if (present_arg(argc, argv, &i)) continue;
        if (!strcmp(argv[i], "--run")) run = 1;
        else if (!strcmp(argv[i], "--headless") || !strcmp(argv[i], "--mute")) ;
        else if (argv[i][0] != '-' || argv[i][1] != '-') ;   /* the game's own */
        else if (!strcmp(argv[i], "--game") && i + 1 < argc) game = argv[++i];
        else if (!strcmp(argv[i], "--watchdog") && i + 1 < argc) g_watchdog_s = strtoul(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--shot") && i + 2 < argc && g_shots < 16) {
            g_shot_s[g_shots] = strtoul(argv[++i], NULL, 0);
            GetFullPathNameA(argv[++i], MAX_PATH, g_shot_file[g_shots++], NULL);
        }
        else if (!strcmp(argv[i], "--key") && i + 1 < argc) { if (!add_input(argv[++i], 0)) return 1; }
        else if (!strcmp(argv[i], "--click") && i + 1 < argc) { if (!add_input(argv[++i], 1)) return 1; }
        else if (!strcmp(argv[i], "--record") && i + 1 < argc) GetFullPathNameA(argv[++i], MAX_PATH, g_record, NULL);
        else if (!strcmp(argv[i], "--skip-movies")) g_skip_movies = 1;
        else if (!strcmp(argv[i], "--classic")) g_classic = 1;
        else if (!strcmp(argv[i], "--fake-pad") && i + 1 < argc)
            g_fake = sscanf(argv[++i], "%f,%f,%f,%f,%x", &g_fake_pad.lx, &g_fake_pad.ly, &g_fake_pad.rx, &g_fake_pad.ry,
                            &g_fake_pad.buttons) >= 4;
        else if (!strcmp(argv[i], "--native-trace")) native32_trace_native = 1;
        else if (!strcmp(argv[i], "--callbacks")) native32_trace_callbacks = 1;
        else {
            printf("usage: es2shell --play [host options]            the whole game (ES.EXE's loop)\n"
                   "       %s --run [host options] [game switches]  one module\n"
                   "host options: [--classic] [--headless] [--mute] [--game DIR] [--watchdog S] [--shot S FILE.bmp]\n"
                   "              [--record FILE.mp4] [--key VK@S[+HOLD]] [--click X,Y@S] [--native-trace] [--callbacks]\n"
                   "              [--scale sharp|smooth|crt|nearest|integer] [--fullscreen|--windowed] [--vsync 0|1] [--gdi]\n",
                   ES2_EXE);
            recomp_trace_help();
            return argv[i][2] == 'h' ? 0 : 1;
        }
    }
    g_scripted = g_ninput > 0;
    GetFullPathNameA(game, MAX_PATH, g_game_dir, NULL);
    {
        char exe[MAX_PATH];
        _snprintf(exe, sizeof exe - 1, "%s\\%s", g_game_dir, ES2_EXE);
        exe[MAX_PATH - 1] = 0;
        native32_hold_image(exe, EXE_BASE);
    }
    SetDllDirectoryA(g_game_dir);     /* cw3220, bwcc32, sos9503 */
    /* The shell parses MCI's "status mov window handle" answer with scanf,
     * not sscanf: cw3220 reads stdin, so give it an empty one (it ignores
     * the result) instead of a console that blocks. Before cw3220 loads:
     * it takes its handles at attach. */
    SetStdHandle(STD_INPUT_HANDLE, CreateFileA("NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                               OPEN_EXISTING, 0, NULL));


    native32_redirect("StretchBlt", (void*)my_StretchBlt);
    native32_redirect("BitBlt", (void*)my_BitBlt);
    if (!g_classic) {
        native32_redirect("CreateWindowExA", (void*)my_CreateWindowExA);
        native32_redirect("PeekMessageA", (void*)my_PeekMessageA);
        native32_redirect("GetClientRect", (void*)my_GetClientRect);
        native32_redirect("GetWindowRect", (void*)my_GetWindowRect);
        native32_redirect("MoveWindow", (void*)my_MoveWindow);
        native32_redirect("SetWindowPos", (void*)my_SetWindowPos);
        native32_redirect("ClientToScreen", (void*)my_ClientToScreen);
        native32_redirect("ScreenToClient", (void*)my_ScreenToClient);
        native32_redirect("ClipCursor", (void*)my_ClipCursor);
        native32_redirect("GetSystemMetrics", (void*)my_GetSystemMetrics);
        native32_redirect("GetCursorPos", (void*)my_GetCursorPos);
        native32_redirect("SetCursorPos", (void*)my_SetCursorPos);
    }
    if (GetEnvironmentVariableA("NATIVE32_HEADLESS", NULL, 0)) {
        if (g_classic) {
            native32_redirect("GetCursorPos", (void*)my_GetCursorPos);
            native32_redirect("SetCursorPos", (void*)my_SetCursorPos);
        }
        native32_redirect("GetKeyState", (void*)my_GetKeyState);
    }
    native32_redirect("mciSendStringA", (void*)my_mciSendStringA);
    {   /* the CD's music: [music] cue, else a .cue beside or above the game */
        char cue[MAX_PATH], up[MAX_PATH] = "", *sl;
        HANDLE h = CreateFileA(g_game_dir, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                               FILE_FLAG_BACKUP_SEMANTICS, NULL);   /* game\ is a junction to the copy */
        if (h != INVALID_HANDLE_VALUE) {
            if (!GetFinalPathNameByHandleA(h, up, MAX_PATH, 0)) up[0] = 0;
            CloseHandle(h);
        }
        if ((sl = strrchr(up, '\\'))) *sl = 0;
        present_ini_get("music", "cue", "", cue, sizeof cue);
        if (!(cue[0] && cue_load(cue)) && !cue_find(g_game_dir) && up[0]) cue_find(up);
        native32_redirect("mciSendCommandA", (void*)my_mciSendCommandA);
    }
    if (!g_classic) {
        native32_redirect("joyGetNumDevs", (void*)my_joyGetNumDevs);
        native32_redirect("joyGetDevCapsA", (void*)my_joyGetDevCapsA);
        native32_redirect("joyGetPosEx", (void*)my_joyGetPosEx);
        native32_redirect("joyGetPos", (void*)my_joyGetPos);
    }
    if (IS_SIM) native32_redirect("PostQuitMessage", (void*)sim_PostQuitMessage);
    native32_init();
    native32_allow_heap_code();
    native32_on_present(on_present);
    AddVectoredExceptionHandler(0, crash);
    printf("Earth Siege 2 recomp host (%s)\n  lifted functions in dispatch: %u\n", ES2_EXE, recomp_dispatch_count);
    if (native32_modules_map(g_game_dir, g_game_dir, g_mods, 1) != 1) {
        fprintf(stderr, "cannot map %s\\%s at 0x%08X\n", g_game_dir, ES2_EXE, EXE_BASE);
        return 1;
    }
    int missing = native32_modules_bind(g_shims + !IS_SIM, (int)(sizeof g_shims / sizeof g_shims[0]) - !IS_SIM);
    if (missing) fprintf(stderr, "warning: %d imports unresolved\n", missing);
    IMAGE_NT_HEADERS32* nt = (IMAGE_NT_HEADERS32*)(uintptr_t)(EXE_BASE + MEM32(EXE_BASE + 0x3C));
    uint32_t entry = EXE_BASE + nt->OptionalHeader.AddressOfEntryPoint;
    if (!run) {
        printf("\n(dry run: mapped and bound; --run enters 0x%08X)\n", entry);
        return missing ? 1 : 0;
    }
    if (!SetCurrentDirectoryA(g_game_dir)) { fprintf(stderr, "cannot enter %s\n", g_game_dir); return 1; }
    if (g_watchdog_s) CloseHandle(CreateThread(NULL, 0, watchdog, NULL, 0, NULL));
    if (g_shots) CloseHandle(CreateThread(NULL, 0, shot_thread, NULL, 0, NULL));
    if (g_ninput) CloseHandle(CreateThread(NULL, 0, input_thread, NULL, 0, NULL));
    if (!native32_attach_imports(EXE_BASE)) return 1;
    printf("  entering 0x%08X\n\n", entry);
    native32_call_guest(entry, 0, NULL);
    record_close();
    printf("\nentry returned eax=%08X\n", g_eax);
    return (int)g_eax;
}

/* Lifted code runs on the host's C stack and nests deeply, so it gets 16 MB on
 * a thread of its own; the first thread is linked with 256 KB (CMakeLists.txt)
 * so its stack fits below the game image (native32_hold_image). */
static int g_argc;
static char** g_argv;
static DWORD WINAPI host_thread(LPVOID unused) { (void)unused; return (DWORD)host_main(g_argc, g_argv); }

int main(int argc, char** argv) {
    DWORD code = 1;
    /* --play hands its options to the children in ES2_OPTS, not on the
     * command line: the game reads that too, and with 30-odd arguments it
     * fails to start ("Unable to initialize Instance"). */
    static char opts[2048], *av[128];
    if (GetEnvironmentVariableA("ES2_OPTS", opts, sizeof opts)) {
        int n = 0;
        for (; n < argc && n < 64; n++) av[n] = argv[n];
        for (char* p = opts; n < 127;) {
            while (*p == ' ') p++;
            if (!*p) break;
            char q = *p == '"' ? *p++ : ' ';
            av[n++] = p;
            while (*p && *p != q) p++;
            if (*p) *p++ = 0;
        }
        av[n] = NULL;
        argc = n;
        argv = av;
    }
    g_argc = argc;
    g_argv = argv;
    HANDLE t = CreateThread(NULL, 16u << 20, host_thread, NULL, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    if (!t) return 1;
    WaitForSingleObject(t, INFINITE);
    GetExitCodeThread(t, &code);
    return (int)code;
}
