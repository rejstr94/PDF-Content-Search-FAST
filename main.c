/* PDF Content Search — Win32 GUI + libpoppler-cpp + Multi-Threading */
#include <windows.h>
#include <shobjidl.h>
#include <shlobj.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <stdlib.h>
#include "poppler_wrapper.h"

#define ID_BTN_FOLDER  101
#define ID_BTN_SEARCH  102
#define ID_BTN_EXPORT  103
#define ID_EDIT_WORD   104
#define ID_LISTBOX     105
#define ID_TIMER_SEARCH 301

static HWND g_hwnd, g_lbl_folder, g_edit_word, g_listbox, g_lbl_status;
static HWND g_btn_folder, g_btn_search, g_btn_export;
static HFONT g_font;

/* ── Dark-Gray Theme ──────────────────────────── */
#define CLR_BG      RGB(45, 45, 48)
#define CLR_CTRL    RGB(60, 60, 65)
#define CLR_TEXT    RGB(210, 210, 210)
#define CLR_BORDER  RGB(80, 80, 85)
static HBRUSH g_br_bg, g_br_ctrl;

static char g_folder[MAX_PATH];

/* ── Dynamische PDF-Listen ────────────────────── */
static char  (*g_pdf_paths)[MAX_PATH] = NULL;
static char  (*g_pdf_names)[MAX_PATH] = NULL;
static int   *g_pdf_matched = NULL;
static int    g_pdf_count;
static int    g_pdf_capacity;

static void ensure_capacity(int needed)
{
    if (needed <= g_pdf_capacity) return;
    int cap = g_pdf_capacity ? g_pdf_capacity : 1024;
    while (cap < needed) cap *= 2;
    g_pdf_paths   = realloc(g_pdf_paths,   cap * sizeof(*g_pdf_paths));
    g_pdf_names   = realloc(g_pdf_names,   cap * sizeof(*g_pdf_names));
    g_pdf_matched = realloc(g_pdf_matched, cap * sizeof(*g_pdf_matched));
    g_pdf_capacity = cap;
}

/* ── Multi-Threading ──────────────────────────── */
typedef struct {
    char word_lower[256];
    volatile LONG next_index;
    volatile LONG done_count;
    volatile LONG match_count;
    volatile LONG stop;
} SearchContext;

static SearchContext g_search;
static int g_searching;
static DWORD g_search_start;
static HANDLE g_threads[256];
static int g_nthreads;

/* ── PDF nach Wort durchsuchen (libpoppler-cpp) ── */
static int pdf_contains_word(const char *path, const char *word_lower)
{
    return poppler_pdf_contains_word(path, word_lower);
}

/* ── Worker-Thread ────────────────────────────── */
static DWORD WINAPI search_worker(LPVOID param)
{
    (void)param;
    while (!g_search.stop) {
        LONG idx = InterlockedIncrement(&g_search.next_index) - 1;
        if (idx >= g_pdf_count) break;
        if (pdf_contains_word(g_pdf_paths[idx], g_search.word_lower)) {
            g_pdf_matched[idx] = 1;
            InterlockedIncrement(&g_search.match_count);
        }
        InterlockedIncrement(&g_search.done_count);
    }
    return 0;
}

/* ── Ordner-Dialog (IFileDialog) ───────────────── */
static int pick_folder(HWND owner, char *out, int sz)
{
    IFileDialog *fd = NULL;
    HRESULT hr = CoCreateInstance(&CLSID_FileOpenDialog, NULL,
                    CLSCTX_INPROC_SERVER, &IID_IFileOpenDialog, (void**)&fd);
    if (FAILED(hr)) return 0;

    DWORD opts;
    fd->lpVtbl->GetOptions(fd, &opts);
    fd->lpVtbl->SetOptions(fd, opts | FOS_PICKFOLDERS);
    hr = fd->lpVtbl->Show(fd, owner);

    int ok = 0;
    if (SUCCEEDED(hr)) {
        IShellItem *si = NULL;
        fd->lpVtbl->GetResult(fd, &si);
        if (si) {
            LPWSTR wp = NULL;
            si->lpVtbl->GetDisplayName(si, SIGDN_FILESYSPATH, &wp);
            if (wp) {
                WideCharToMultiByte(CP_ACP, 0, wp, -1, out, sz, NULL, NULL);
                CoTaskMemFree(wp);
                ok = 1;
            }
            si->lpVtbl->Release(si);
        }
    }
    fd->lpVtbl->Release(fd);
    return ok;
}

/* ── Suche starten ────────────────────────────── */
static void do_search(void)
{
    if (g_searching) return;

    char word[256];
    GetWindowTextA(g_edit_word, word, sizeof(word));
    if (!word[0] || !g_folder[0]) return;

    /* lowercase suchwort */
    for (int i = 0; word[i]; i++)
        g_search.word_lower[i] = (char)tolower((unsigned char)word[i]);
    g_search.word_lower[strlen(word)] = '\0';

    /* PDFs im ordner finden */
    char pattern[MAX_PATH];
    snprintf(pattern, MAX_PATH, "%s\\*.pdf", g_folder);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) {
        MessageBoxA(g_hwnd, "Keine PDFs im Ordner.", "Info", MB_OK);
        return;
    }

    g_pdf_count = 0;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        ensure_capacity(g_pdf_count + 1);
        snprintf(g_pdf_paths[g_pdf_count], MAX_PATH, "%s\\%s", g_folder, fd.cFileName);
        strncpy(g_pdf_names[g_pdf_count], fd.cFileName, MAX_PATH - 1);
        g_pdf_names[g_pdf_count][MAX_PATH - 1] = '\0';
        g_pdf_matched[g_pdf_count] = 0;
        g_pdf_count++;
    } while (FindNextFileA(h, &fd));
    FindClose(h);

    /* GUI vorbereiten */
    SendMessageA(g_listbox, LB_RESETCONTENT, 0, 0);
    SetWindowTextA(g_lbl_status, "Suche laeuft...");
    EnableWindow(g_btn_search, FALSE);
    EnableWindow(g_btn_folder, FALSE);
    EnableWindow(g_btn_export, FALSE);

    /* Search-Context initialisieren */
    g_search.next_index = 0;
    g_search.done_count = 0;
    g_search.match_count = 0;
    g_search.stop = 0;
    g_searching = 1;
    g_search_start = GetTickCount();

    /* Worker-Threads starten */
    SYSTEM_INFO sysinfo;
    GetSystemInfo(&sysinfo);
    g_nthreads = (int)sysinfo.dwNumberOfProcessors * 2;
    if (g_nthreads > 256) g_nthreads = 256;
    if (g_nthreads < 1)  g_nthreads = 1;

    for (int i = 0; i < g_nthreads; i++)
        g_threads[i] = CreateThread(NULL, 0, search_worker, NULL, 0, NULL);

    /* Timer fuer Fortschrittsanzeige */
    SetTimer(g_hwnd, ID_TIMER_SEARCH, 100, NULL);
}

/* ── Suche fertig (wird vom Timer aufgerufen) ── */
static void search_finished(void)
{
    KillTimer(g_hwnd, ID_TIMER_SEARCH);

    /* auf alle Threads warten */
    WaitForMultipleObjects(g_nthreads, g_threads, TRUE, 5000);
    for (int i = 0; i < g_nthreads; i++)
        CloseHandle(g_threads[i]);

    g_searching = 0;

    /* Ergebnisse in Listbox */
    SendMessageA(g_listbox, WM_SETREDRAW, FALSE, 0);
    for (int i = 0; i < g_pdf_count; i++) {
        if (g_pdf_matched[i])
            SendMessageA(g_listbox, LB_ADDSTRING, 0, (LPARAM)g_pdf_names[i]);
    }
    SendMessageA(g_listbox, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g_listbox, NULL, TRUE);

    /* finale Status-Zeile mit Dauer */
    DWORD elapsed = GetTickCount() - g_search_start;
    LONG matches = g_search.match_count;
    char word[256];
    GetWindowTextA(g_edit_word, word, sizeof(word));
    char status[256];
    snprintf(status, sizeof(status), "%ld von %d PDFs enthalten \"%s\" (%.1f Sek.)",
             matches, g_pdf_count, word, elapsed / 1000.0);
    SetWindowTextA(g_lbl_status, status);

    EnableWindow(g_btn_search, TRUE);
    EnableWindow(g_btn_folder, TRUE);
    EnableWindow(g_btn_export, matches > 0);
}

/* ── Export ─────────────────────────────────────── */
static void do_export(void)
{
    char word[256];
    GetWindowTextA(g_edit_word, word, sizeof(word));

    char target[MAX_PATH];
    if (!pick_folder(g_hwnd, target, MAX_PATH)) return;

    char sub[MAX_PATH];
    snprintf(sub, MAX_PATH, "%s\\%s", target, word);
    CreateDirectoryA(sub, NULL);

    int n = 0;
    for (int i = 0; i < g_pdf_count; i++) {
        if (!g_pdf_matched[i]) continue;
        char dest[MAX_PATH];
        snprintf(dest, MAX_PATH, "%s\\%s", sub, g_pdf_names[i]);
        if (CopyFileA(g_pdf_paths[i], dest, FALSE)) n++;
    }

    char msg[512];
    snprintf(msg, sizeof(msg), "%d PDFs kopiert nach:\n%s", n, sub);
    MessageBoxA(g_hwnd, msg, "Export fertig", MB_OK | MB_ICONINFORMATION);
}

/* ── Window Proc ───────────────────────────────── */
static LRESULT CALLBACK WndProc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case ID_BTN_FOLDER:
            if (!g_searching && pick_folder(wnd, g_folder, MAX_PATH)) {
                SetWindowTextA(g_lbl_folder, g_folder);
                EnableWindow(g_btn_search, TRUE);
                SendMessageA(g_listbox, LB_RESETCONTENT, 0, 0);
                SetWindowTextA(g_lbl_status, "");
                EnableWindow(g_btn_export, FALSE);
            }
            return 0;
        case ID_BTN_SEARCH:
            do_search();
            return 0;
        case ID_BTN_EXPORT:
            do_export();
            return 0;
        }
        break;

    case WM_TIMER:
        if (wp == ID_TIMER_SEARCH) {
            LONG done = g_search.done_count;
            LONG matches = g_search.match_count;
            char status[256];
            snprintf(status, sizeof(status), "%ld / %d PDFs geprueft (%ld Treffer)",
                     done, g_pdf_count, matches);
            SetWindowTextA(g_lbl_status, status);

            if (done >= g_pdf_count)
                search_finished();
        }
        return 0;

    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
        SetTextColor((HDC)wp, CLR_TEXT);
        SetBkColor((HDC)wp, CLR_BG);
        return (LRESULT)g_br_bg;

    case WM_CTLCOLOREDIT:
        SetTextColor((HDC)wp, CLR_TEXT);
        SetBkColor((HDC)wp, CLR_CTRL);
        return (LRESULT)g_br_ctrl;

    case WM_CTLCOLORLISTBOX:
        SetTextColor((HDC)wp, CLR_TEXT);
        SetBkColor((HDC)wp, CLR_CTRL);
        return (LRESULT)g_br_ctrl;

    case WM_DESTROY:
        if (g_searching) {
            g_search.stop = 1;
            WaitForMultipleObjects(g_nthreads, g_threads, TRUE, 5000);
            for (int i = 0; i < g_nthreads; i++)
                CloseHandle(g_threads[i]);
        }
        free(g_pdf_paths);
        free(g_pdf_names);
        free(g_pdf_matched);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(wnd, msg, wp, lp);
}

/* ── WinMain ───────────────────────────────────── */
int WINAPI WinMain(HINSTANCE hInst, HINSTANCE prev, LPSTR cmd, int show)
{
    (void)prev; (void)cmd; (void)show;

    OleInitialize(NULL);

    WNDCLASSW wc = {0};
    wc.lpfnWndProc  = WndProc;
    wc.hInstance     = hInst;
    wc.hCursor       = LoadCursor(NULL, IDC_ARROW);
    g_br_bg   = CreateSolidBrush(CLR_BG);
    g_br_ctrl = CreateSolidBrush(CLR_CTRL);
    wc.hbrBackground = g_br_bg;
    wc.lpszClassName = L"PDFSearch";
    RegisterClassW(&wc);

    g_hwnd = CreateWindowW(L"PDFSearch", L"PDF Content Search",
        WS_OVERLAPPEDWINDOW | WS_VISIBLE,
        CW_USEDEFAULT, CW_USEDEFAULT, 560, 420,
        NULL, NULL, hInst, NULL);

    g_font = CreateFontA(-14, 0, 0, 0, FW_NORMAL, 0, 0, 0,
        DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Segoe UI");

    #define CW(cls, txt, style, x, y, w, h, id) \
        { HWND c = CreateWindowA(cls, txt, WS_CHILD|WS_VISIBLE|style, \
            x, y, w, h, g_hwnd, (HMENU)(INT_PTR)id, hInst, NULL); \
          SendMessageA(c, WM_SETFONT, (WPARAM)g_font, TRUE); \
          if (id == ID_BTN_FOLDER)  g_btn_folder = c; \
          if (id == ID_BTN_SEARCH)  g_btn_search = c; \
          if (id == ID_BTN_EXPORT)  g_btn_export = c; \
          if (id == ID_EDIT_WORD)   g_edit_word  = c; \
          if (id == ID_LISTBOX)     g_listbox    = c; \
          if (id == 200)            g_lbl_folder = c; \
          if (id == 201)            g_lbl_status = c; }

    CW("BUTTON", "Ordner waehlen...", 0, 10, 10, 130, 28, ID_BTN_FOLDER);
    CW("STATIC", "Kein Ordner gewaehlt", SS_LEFTNOWORDWRAP, 150, 15, 390, 20, 200);
    CW("STATIC", "Suchwort:", 0, 10, 50, 70, 20, 0);
    CW("EDIT", "", WS_BORDER|ES_AUTOHSCROLL, 80, 47, 340, 24, ID_EDIT_WORD);
    CW("BUTTON", "Suchen", 0, 430, 46, 100, 26, ID_BTN_SEARCH);
    CW("LISTBOX", "", WS_BORDER|WS_VSCROLL|LBS_NOINTEGRALHEIGHT, 10, 82, 520, 230, ID_LISTBOX);
    CW("STATIC", "", 0, 10, 318, 520, 20, 201);
    CW("BUTTON", "Exportieren", 0, 10, 345, 520, 30, ID_BTN_EXPORT);

    EnableWindow(g_btn_search, FALSE);
    EnableWindow(g_btn_export, FALSE);

    MSG m;
    while (GetMessageW(&m, NULL, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }

    DeleteObject(g_font);
    DeleteObject(g_br_bg);
    DeleteObject(g_br_ctrl);
    OleUninitialize();
    return 0;
}
