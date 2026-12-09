// A stand-in for Antigravity's agy CLI (see tests/agy-provider.ts): answers in
// agy's stream-json, echoing what it was given so the test can check it.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void PrintJsonString(const char* s) {
    putchar('"');
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') {
            printf("\\%c", c);
        } else if (c == '\n') {
            printf("\\n");
        } else if (c == '\r') {
            printf("\\r");
        } else if (c < 0x20) {
            printf("\\u%04x", c);
        } else {
            putchar(c);
        }
    }
    putchar('"');
}

int main(int argc, char** argv) {
    const char* prompt = "";
    const char* conversation = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-p") == 0 && i + 1 < argc) prompt = argv[i + 1];
        if (strcmp(argv[i], "--conversation") == 0 && i + 1 < argc) conversation = argv[i + 1];
    }
    if (conversation) {
        // what agy says for an id it doesn't have (#6685)
        printf("{\"event\":\"result\",\"status\":\"ERROR\",\"error\":\"conversation \\\"%s\\\" not found\"}\n",
               conversation);
        return 1;
    }
    puts("{\"event\":\"init\",\"conversation_id\":\"6c1d5ad2-0d8e-4b43-9f7e-0123456789ab\"}");
    char reply[8192];
    const char* noColor = getenv("NO_COLOR");
    const char* noUpdate = getenv("AGY_CLI_DISABLE_AUTO_UPDATE");
    snprintf(reply, sizeof(reply), "NO_COLOR=%s UPDATE=%s CLAUDECODE=%s PROMPT=%s", noColor ? noColor : "-",
             noUpdate ? noUpdate : "-", getenv("CLAUDECODE") ? "set" : "-", prompt);
    printf("{\"event\":\"step_update\",\"step_type\":\"agent_response\",\"text_delta\":");
    PrintJsonString(reply);
    puts("}");
    puts("{\"event\":\"result\",\"status\":\"SUCCESS\"}");
    return 0;
}
