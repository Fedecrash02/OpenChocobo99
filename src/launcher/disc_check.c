#include "disc_check.h"
#include "formats/iso9660.h"
#include <bcrypt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RAW_SECTOR  2352u       /* MODE2/2352: the data starts at byte 24 */
#define RAW_DATA    24u
#define MAX_PROGRAM (2u * 1024 * 1024)

/* ------------------------------------------------------------------- check -- */

typedef struct {
    HWND    window;
    WPARAM  id;
    wchar_t path[MAX_PATH * 4];
} Job;

static bool read_sector(void *file, uint32_t lba, uint8_t *data) {
    LARGE_INTEGER at = { .QuadPart = (LONGLONG)lba * RAW_SECTOR + RAW_DATA };
    DWORD n;
    return SetFilePointerEx(file, at, NULL, FILE_BEGIN) && ReadFile(file, data, ISO_SECTOR, &n, NULL) && n == ISO_SECTOR;
}

/* The program that the console starts: "BOOT = cdrom:\SLUS_008.44;1" in SYSTEM.CNF. */
static bool find_program(HANDLE file, char *name, size_t size) {
    uint8_t text[ISO_SECTOR + 1] = {0};
    uint32_t lba, length;
    if (!iso_find(read_sector, file, "SYSTEM.CNF", &lba, &length) || !read_sector(file, lba, text)) return false;
    const char *p = strstr((const char *)text, "cdrom:");
    if (!p) return false;
    p += strlen("cdrom:");
    p += strspn(p, "\\/");
    const size_t n = strcspn(p, "; \t\r\n");
    if (n == 0 || n >= size) return false;
    memcpy(name, p, n);
    name[n] = '\0';
    return true;
}

static bool hash_program(const Job *job, HANDLE file, DiscResult *r) {
    uint32_t lba, size;
    if (!iso_find(read_sector, file, r->program, &lba, &size) || size > MAX_PROGRAM) return false;

    BCRYPT_ALG_HANDLE md5 = NULL;
    BCRYPT_HASH_HANDLE hash = NULL;
    uint8_t digest[16];
    bool ok = BCryptOpenAlgorithmProvider(&md5, BCRYPT_MD5_ALGORITHM, NULL, 0) == 0 &&
              BCryptCreateHash(md5, &hash, NULL, 0, NULL, 0, 0) == 0 &&
              BCryptHashData(hash, (PUCHAR)r->program, (ULONG)strlen(r->program), 0) == 0;
    for (uint32_t done = 0; ok && done < size; done += ISO_SECTOR, lba++) {
        uint8_t data[ISO_SECTOR];
        const uint32_t n = size - done < ISO_SECTOR ? size - done : ISO_SECTOR;
        ok = read_sector(file, lba, data) && BCryptHashData(hash, data, n, 0) == 0;
        if (done % (16 * ISO_SECTOR) == 0) PostMessageW(job->window, WM_DISC_PROGRESS, job->id, (LPARAM)((uint64_t)done * 1000 / size));
    }
    ok = ok && BCryptFinishHash(hash, digest, sizeof(digest), 0) == 0;
    if (hash) BCryptDestroyHash(hash);
    if (md5) BCryptCloseAlgorithmProvider(md5, 0);
    for (int i = 0; ok && i < 16; i++) snprintf(r->md5 + i * 2, 3, "%02x", digest[i]);
    return ok;
}

static DiscState state_of(const DiscResult *r) {
    return strcmp(r->md5, DISC_EXPECTED_MD5) == 0 ? DISC_OK : DISC_WRONG;
}

static void check(const Job *job, DiscResult *r) {
    HANDLE file = CreateFileW(job->path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (file == INVALID_HANDLE_VALUE) { r->state = DISC_CANNOT_OPEN; return; }
    LARGE_INTEGER size = {0};
    GetFileSizeEx(file, &size);
    const uint32_t sectors = iso_volume_sectors(read_sector, file);
    if (sectors == 0) r->state = DISC_NOT_A_DISC;
    else if (size.QuadPart < (LONGLONG)sectors * RAW_SECTOR) r->state = DISC_INCOMPLETE;
    else if (!find_program(file, r->program, sizeof(r->program)) || !hash_program(job, file, r)) r->state = DISC_NOT_A_DISC;
    else r->state = state_of(r);
    CloseHandle(file);
}

static DWORD WINAPI check_thread(void *param) {
    Job *job = param;
    DiscResult *r = calloc(1, sizeof(*r));
    if (r) {
        check(job, r);
        if (!PostMessageW(job->window, WM_DISC_DONE, job->id, (LPARAM)r)) free(r);
    }
    free(job);
    return 0;
}

WPARAM disc_check_start(HWND window, const wchar_t *path) {
    static WPARAM last = 0;
    Job *job = calloc(1, sizeof(*job));
    last++;
    if (!job) return last;
    job->window = window;
    job->id = last;
    lstrcpynW(job->path, path, ARRAYSIZE(job->path));
    HANDLE thread = CreateThread(NULL, 0, check_thread, job, 0, NULL);
    if (thread) CloseHandle(thread);
    else check_thread(job);
    return last;
}

/* ------------------------------------------------------------------- cache -- */

static wchar_t g_ini[MAX_PATH + 32];
#define SECTION L"disc"

void disc_cache_open(const wchar_t *ini) {
    lstrcpynW(g_ini, ini, ARRAYSIZE(g_ini));
    /* With this mark the profile functions keep the file in UTF-16: any path fits. */
    HANDLE f = CreateFileW(ini, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD n;
    WriteFile(f, L"\xFEFF[disc]\r\n", 9 * sizeof(wchar_t), &n, NULL);
    CloseHandle(f);
}

void disc_cache_path(wchar_t *path, DWORD size) {
    GetPrivateProfileStringW(SECTION, L"path", L"", path, size, g_ini);
}

/* Size and time of the last change, as text; false if the file is not there. */
static bool stamp(const wchar_t *path, wchar_t *text, int length) {
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExW(path, GetFileExInfoStandard, &a) || (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return false;
    const ULONGLONG size = (ULONGLONG)a.nFileSizeHigh << 32 | a.nFileSizeLow;
    const ULONGLONG time = (ULONGLONG)a.ftLastWriteTime.dwHighDateTime << 32 | a.ftLastWriteTime.dwLowDateTime;
    swprintf(text, length, L"%llu %llu", size, time);
    return true;
}

bool disc_cache_find(const wchar_t *path, DiscResult *result) {
    wchar_t text[MAX_PATH * 4], now[64], md5[33], program[32];
    disc_cache_path(text, ARRAYSIZE(text));
    if (lstrcmpiW(text, path) != 0 || !stamp(path, now, ARRAYSIZE(now))) return false;
    GetPrivateProfileStringW(SECTION, L"size_time", L"", text, ARRAYSIZE(text), g_ini);
    if (lstrcmpW(text, now) != 0) return false;
    GetPrivateProfileStringW(SECTION, L"md5", L"", md5, ARRAYSIZE(md5), g_ini);
    GetPrivateProfileStringW(SECTION, L"program", L"", program, ARRAYSIZE(program), g_ini);
    if (lstrlenW(md5) != 32) return false;
    snprintf(result->md5, sizeof(result->md5), "%ls", md5);
    snprintf(result->program, sizeof(result->program), "%ls", program);
    result->state = state_of(result);
    return true;
}

void disc_cache_store(const wchar_t *path, const DiscResult *result) {
    wchar_t text[64] = L"";
    stamp(path, text, ARRAYSIZE(text));
    WritePrivateProfileStringW(SECTION, L"path", path, g_ini);
    WritePrivateProfileStringW(SECTION, L"size_time", text, g_ini);
    swprintf(text, ARRAYSIZE(text), L"%hs", result->program);
    WritePrivateProfileStringW(SECTION, L"program", text, g_ini);
    swprintf(text, ARRAYSIZE(text), L"%hs", result->md5);
    WritePrivateProfileStringW(SECTION, L"md5", text, g_ini);
}
