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

int wmain(int argc, wchar_t **argv)
{
    static const wchar_t *const names[] = {
        L"BB_CONFIG", L"BB_INPUT_CONFIG", L"BB_GPU_USER_DIR", L"BB_VBLANK_HZ", L"BB_FPS_LIMIT",
        L"BB_PRESENT_MODE", L"BB_READBACK_SMALL_BUFFERS", L"BB_READBACK_SMALL_GATE",
        L"BB_READBACK_SMALL_MAX", L"BB_READBACK_TARGETS", L"BB_UPNP", L"BB_LOG_BUFFER",
        L"BB_WINDOW_SIZE", L"BB_FULLSCREEN", L"BB_USER_NAME", L"TEMP", L"TMP"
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
    const wchar_t *guest = NULL;
    for (int i = 1; i + 1 < argc; ++i)
    {
        if (!wcscmp(argv[i], L"--output")) path = argv[++i];
        else if (!wcscmp(argv[i], L"--exit-code")) exit_code = argv[++i];
        else if (!wcscmp(argv[i], L"--guest-args")) guest = argv[++i];
    }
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
    if (!exit_code) Sleep(INFINITE);
    return (int)code;
}
