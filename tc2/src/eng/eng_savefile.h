/*
 * eng_savefile.h -- THE ONE WAY A GAME WRITES A SAVE FILE (EEPROM / NVRAM image, high scores): all of it or none of it. Header only.
 *
 *   eng_save_file(path, data, size, careful)
 *
 * The bytes go to <path>.tmp, every step is checked (a full disk shows up at fclose), and only a complete file takes the old one's place, in one
 * step: at no moment is there no save file, or half of one. On failure the old file is still there, the .tmp is gone and the answer is false -- the
 * caller keeps its "changed" state, says so in the log, and tries again at its next save.
 *
 * Windows: rename() REFUSES when the target exists, so a plain rename() works once, for the first save, and never again (Prop Cycle's scores and
 * Cyber Sled's NVRAM until 2026-12); remove() + rename() leaves a moment without a file. MoveFileEx replaces in one step.
 *
 * careful = true: also flush to the disk (a power cut) and, on Windows, retry for up to 0.2 s when a virus scanner or a backup has the file open.
 * For saves at the end of a game or at exit; a save made every few seconds during play passes false, so a frame never waits for the disk.
 *
 * tc2/src/eng/eng_savefile.h is a byte-identical copy (that tree is exported on its own): change both. Test: tools/savefile_test.c.
 */
#ifndef ENG_SAVEFILE_H
#define ENG_SAVEFILE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <io.h>
#undef IN                                  /* windows.h defines IN empty; ss22_board.c has its own IN(base, len) */
#else
#include <unistd.h>
#endif

static inline bool eng_save_file(const char *path, const void *data, size_t size, bool careful)
{
    char tmp[1200];
    if (!path || !*path || (size_t)snprintf(tmp, sizeof tmp, "%s.tmp", path) >= sizeof tmp) return false;
    FILE *f = fopen(tmp, "wb");
    if (!f) return false;
    bool ok = fwrite(data, 1, size, f) == size && fflush(f) == 0;
#ifdef _WIN32
    if (ok && careful) ok = _commit(_fileno(f)) == 0;
#else
    if (ok && careful) ok = fsync(fileno(f)) == 0;
#endif
    ok = fclose(f) == 0 && ok;
    if (ok) {
#ifdef _WIN32
        int tries = careful ? 10 : 1;           /* not in the for: Prop Cycle's Windows build compiles as C89 */
        for (; ; Sleep(20)) {
            if ((ok = MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING | (careful ? MOVEFILE_WRITE_THROUGH : 0)) != 0)) break;
            const DWORD e = GetLastError();
            if (--tries <= 0 || (e != ERROR_SHARING_VIOLATION && e != ERROR_ACCESS_DENIED && e != ERROR_LOCK_VIOLATION)) break;
        }
#else
        ok = rename(tmp, path) == 0;
#endif
    }
    if (!ok) remove(tmp);
    return ok;
}
#endif
