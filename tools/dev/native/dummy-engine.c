#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static void write_string(FILE *output, const char *text)
{
    fputc('"', output);
    for (; *text; ++text)
    {
        const unsigned char byte = (unsigned char)*text;
        if (byte == '"' || byte == '\\') fputc('\\', output);
        if (byte < 32) fprintf(output, "\\u%04x", (unsigned int)byte);
        else fputc(byte, output);
    }
    fputc('"', output);
}

static int write_wide(FILE *output, const wchar_t *text)
{
    const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, -1, NULL, 0, NULL, NULL);
    char *bytes = size ? malloc((size_t)size) : NULL;
    if (!bytes) return 0;
    const int ok = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, -1, bytes, size, NULL, NULL);
    if (ok) write_string(output, bytes);
    free(bytes);
    return ok;
}

static int write_guest(FILE *output, const wchar_t *path)
{
    FILE *input;
    if (_wfopen_s(&input, path, L"rb")) return 0;
    char *bytes = malloc(1024 * 1024 + 1);
    if (!bytes)
    {
        fclose(input);
        return 0;
    }
    const size_t size = fread(bytes, 1, 1024 * 1024 + 1, input);
    int ok = !ferror(input) && size <= 1024 * 1024 && !memchr(bytes, '\0', size);
    fclose(input);
    if (ok && size) ok = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes, (int)size, NULL, 0);
    if (ok)
    {
        bytes[size] = '\0';
        write_string(output, bytes);
    }
    free(bytes);
    return ok;
}

/* The head-to-head result file as the runtime writes it (--show23-versus-result): replaced whole. */
static int write_result(const wchar_t *path, const wchar_t *mode, const char *state, int final, const char *reason)
{
    wchar_t temporary[32768];
    if (swprintf_s(temporary, ARRAYSIZE(temporary), L"%ls.tmp", path) < 0) return 0;
    FILE *output;
    if (_wfopen_s(&output, temporary, L"wb")) return 0;
    const int host = mode && !wcsncmp(mode, L"host", 4);
    const wchar_t *peer = mode && wcschr(mode, L':') ? wcschr(mode, L':') + 1 : L"";
    fprintf(output, "{\"versus_protocol\":1,\"role\":\"%s\",\"peer\":", host ? "host" : "join");
    int ok = write_wide(output, peer);
    fprintf(output, ",\"connection_established\":true,\"packets_in\":%d,\"packets_out\":%d,\"end_reason\":\"%s\","
            "\"state\":\"%s\",\"final\":%s}\n", final ? 40 : 4, final ? 41 : 5, reason, state, final ? "true" : "false");
    if (fclose(output)) ok = 0;
    if (!ok || !MoveFileExW(temporary, path, MOVEFILE_REPLACE_EXISTING))
    {
        DeleteFileW(temporary);
        return 0;
    }
    return 1;
}

/* Only built for --update-fixture. Coordinate the window with the external test by file. */
static int window_fixture(const wchar_t *control)
{
    wchar_t show[32768], finish[32768];
    if (swprintf_s(show, ARRAYSIZE(show), L"%ls\\show", control) < 0 ||
        swprintf_s(finish, ARRAYSIZE(finish), L"%ls\\exit", control) < 0)
        return 2;
    HWND window = NULL;
    const ULONGLONG deadline = GetTickCount64() + 120000;
    while (GetTickCount64() < deadline && GetFileAttributesW(finish) == INVALID_FILE_ATTRIBUTES)
    {
        if (!window && GetFileAttributesW(show) != INVALID_FILE_ATTRIBUTES)
        {
            const int x = GetSystemMetrics(SM_XVIRTUALSCREEN) + GetSystemMetrics(SM_CXVIRTUALSCREEN) + 64;
            const int y = GetSystemMetrics(SM_YVIRTUALSCREEN);
            window = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"STATIC", L"Fixture engine",
                WS_POPUP, x, y, 160, 100, NULL, NULL, GetModuleHandleW(NULL), NULL);
            if (!window) return 3;
            ShowWindow(window, SW_SHOWNOACTIVATE);
        }
        MSG message;
        while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&message);
        Sleep(20);
    }
    if (window) DestroyWindow(window);
    return GetFileAttributesW(finish) == INVALID_FILE_ATTRIBUTES ? 4 : 0;
}

int wmain(int argc, wchar_t **argv)
{
    static const wchar_t *const names[] = {
        L"BB_EDITION", L"BB_EDITION_TEAMS", L"BB_EDITION_ORIGINALS", L"BB_MODS_MANIFEST", L"BB_CONFIG", L"BB_INPUT_CONFIG", L"BB_GPU_USER_DIR", L"BB_VBLANK_HZ", L"BB_FPS_LIMIT",
        L"BB_PRESENT_MODE", L"BB_READBACK_SMALL_BUFFERS", L"BB_READBACK_SMALL_GATE",
        L"BB_READBACK_SMALL_MAX", L"BB_READBACK_TARGETS", L"BB_UPNP", L"BB_LOG_BUFFER",
        L"BB_WINDOW_SIZE", L"BB_FULLSCREEN", L"BB_USER_NAME", L"TEMP", L"TMP",
        /* The Show 24 engine's run.py settings. */
        L"BB_EXE", L"BB_LOADEXEC_FILE", L"BB_IME_TEXT", L"BB_SHOW20_PORT", L"BB_SHOW20_PUBLIC_KEY",
        /* Show 24 online play: the account friend-runtime-env printed. */
        L"BB_LOCAL_ACCOUNT_ID",
        /* Rehearsal test hooks (--test-env). */
        L"BB_PAD_FILE", L"BB_AUDIO", L"BB_FRAME_DUMP_TRIGGER", L"BB_DUMP_DIR"
    };
    // The runtime's capability query: one line on stdout, nothing started.
    if (argc == 2 && !wcscmp(argv[1], L"--show23-capabilities"))
    {
        fputs("versus 1\n", stdout);
        return fflush(stdout) ? 3 : 0;
    }
    wchar_t env_output[32768], exit_text[32];
    const DWORD output_size = GetEnvironmentVariableW(L"LAUNCHER_FIXTURE_ENGINE_OUTPUT", env_output, ARRAYSIZE(env_output));
    const DWORD exit_size = GetEnvironmentVariableW(L"LAUNCHER_FIXTURE_ENGINE_EXIT", exit_text, ARRAYSIZE(exit_text));
    const wchar_t *path = output_size && output_size < ARRAYSIZE(env_output) ? env_output : NULL;
    const wchar_t *exit_code = exit_size && exit_size < ARRAYSIZE(exit_text) ? exit_text : NULL;
    const wchar_t *guest = NULL, *versus = NULL, *result = NULL;
    for (int i = 1; i + 1 < argc; ++i)
    {
        if (!wcscmp(argv[i], L"--output")) path = argv[++i];
        else if (!wcscmp(argv[i], L"--exit-code")) exit_code = argv[++i];
        else if (!wcscmp(argv[i], L"--guest-args")) guest = argv[++i];
        else if (!wcscmp(argv[i], L"--show23-versus")) versus = argv[++i];
        else if (!wcscmp(argv[i], L"--show23-versus-result")) result = argv[++i];
    }
    if (result && !write_result(result, versus, "running", 0, "none")) return 3;
    wchar_t *end = NULL;
    const long code = exit_code ? wcstol(exit_code, &end, 10) : 0;
    if (!path || !*path || (exit_code && (end == exit_code || *end || code < 0 || code > 255))) return 2;
    wchar_t temporary[32768];
    if (swprintf_s(temporary, ARRAYSIZE(temporary), L"%ls.%lu.tmp", path, GetCurrentProcessId()) < 0) return 2;
    FILE *output;
    if (_wfopen_s(&output, temporary, L"wb")) return 3;

    fprintf(output, "{\"pid\":%lu,\"argv\":[", GetCurrentProcessId());
    int ok = 1;
    for (int i = 0; ok && i < argc; ++i)
    {
        if (i) fputc(',', output);
        ok = write_wide(output, argv[i]);
    }
    fputs("],\"environment\":{", output);
    int comma = 0;
    for (size_t i = 0; ok && i < ARRAYSIZE(names); ++i)
    {
        wchar_t value[32768];
        const DWORD size = GetEnvironmentVariableW(names[i], value, ARRAYSIZE(value));
        if (!size || size >= ARRAYSIZE(value)) continue;
        if (comma) fputc(',', output);
        comma = 1;
        ok = write_wide(output, names[i]);
        fputc(':', output);
        ok = ok && write_wide(output, value);
    }
    fputs("},\"guestArguments\":", output);
    if (guest) ok = ok && write_guest(output, guest);
    else fputs("null", output);
    fputs("}\n", output);
    if (fclose(output)) ok = 0;
    if (!ok || !MoveFileExW(temporary, path, MOVEFILE_REPLACE_EXISTING))
    {
        DeleteFileW(temporary);
        return 3;
    }
    wchar_t window_control[32768];
    const DWORD window_size = GetEnvironmentVariableW(L"LAUNCHER_FIXTURE_ENGINE_WINDOW",
        window_control, ARRAYSIZE(window_control));
    if (window_size) return window_size < ARRAYSIZE(window_control) ? window_fixture(window_control) : 2;

    /* LAUNCHER_FIXTURE_ENGINE_FINISH names a file: once it exists, its first word is the end reason the
       final result file reports ("QUIT_ON", ...), as if the window had been closed, and the stand-in exits 0. */
    wchar_t finish[32768];
    const DWORD finish_size = GetEnvironmentVariableW(L"LAUNCHER_FIXTURE_ENGINE_FINISH", finish, ARRAYSIZE(finish));
    if (!exit_code && result && finish_size && finish_size < ARRAYSIZE(finish))
    {
        for (;;)
        {
            FILE *input;
            if (!_wfopen_s(&input, finish, L"rb"))
            {
                char reason[32] = {0};
                const size_t size = fread(reason, 1, sizeof(reason) - 1, input);
                fclose(input);
                size_t length = 0;
                while (length < size && ((reason[length] >= 'A' && reason[length] <= 'Z') || reason[length] == '_' ||
                                         (reason[length] >= 'a' && reason[length] <= 'z'))) ++length;
                reason[length] = '\0';
                return write_result(result, versus, "window closed", 1, length ? reason : "none") ? 0 : 3;
            }
            Sleep(100);
        }
    }
    if (!exit_code) Sleep(INFINITE);
    return (int)code;
}
