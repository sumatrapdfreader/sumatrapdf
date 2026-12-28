#include <stdio.h>
#include <string.h>
#include <windows.h>

int main(int argc, char** argv) {
    if (argc > 1 && strcmp(argv[1], "app-server") == 0) {
        return 1;
    }
    const char* prompt = argc > 1 ? argv[argc - 1] : "";
    if (strcmp(prompt, "codex-mock-tool") == 0) {
        Sleep(15000);
        return 0;
    }
    if (strstr(prompt, "codex-stop-test")) {
        // A running tool inherits the pipe. Stopping only the CLI leaves it running.
        STARTUPINFOA si = {sizeof(si)};
        PROCESS_INFORMATION pi = {0};
        char cmd[] = "codex.exe codex-mock-tool";
        char exe[MAX_PATH];
        if (!GetModuleFileNameA(NULL, exe, MAX_PATH) ||
            !CreateProcessA(exe, cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) return 1;
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        FILE* f = fopen("running.txt", "w");
        if (!f) return 1;
        fprintf(f, "%lu %lu", GetCurrentProcessId(), pi.dwProcessId);
        fclose(f);
        Sleep(30000);
        return 0;
    }
    if (strstr(prompt, "codex-after-stop")) {
        FILE* f = fopen("resumed.txt", "w");
        if (!f) return 1;
        fputs(argv[argc - 2], f);
        fclose(f);
    }
    if (strstr(prompt, "codex-turn-failed")) {
        puts("{\"type\":\"turn.failed\",\"error\":{\"message\":\"Selected model requires a newer CLI\"}}");
        return 1;
    }
    if (strstr(prompt, "codex-error")) {
        // like codex 0.x: a retry, then the error twice, the second time in turn.failed
        const char* api = "{\\\"type\\\":\\\"error\\\",\\\"status\\\":400,\\\"error\\\":{\\\"message\\\":"
                          "\\\"Selected model is unavailable\\\"}}";
        puts("{\"type\":\"error\",\"message\":\"Reconnecting... 1/5\"}");
        printf("{\"type\":\"error\",\"message\":\"%s\"}\n", api);
        printf("{\"type\":\"turn.failed\",\"error\":{\"message\":\"%s\"}}\n", api);
        return 1;
    }
    if (strstr(prompt, "codex-plain-error")) {
        fputs("error: unexpected argument '--json'\n", stderr);
        return 1;
    }
    const char* model = "missing";
    for (int i = 1; i + 1 < argc; i++) {
        if (strcmp(argv[i], "-m") == 0) model = argv[i + 1];
    }
    printf("{\"type\":\"item.completed\",\"item\":{\"type\":\"agent_message\",\"text\":\"%s\"}}\n", model);
    return 0;
}
