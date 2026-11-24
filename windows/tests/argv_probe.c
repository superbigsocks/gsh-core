#include <stdio.h>
#include <string.h>

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--read-input")) {
        char line[128];
        fputs("GSH-NATIVE-INPUT:", stdout);
        fflush(stdout);
        if (!fgets(line, sizeof(line), stdin) || strcmp(line, "answer\n")) return 9;
        puts("GSH-NATIVE-OK");
        return 0;
    }
    if (argc != 5 || strcmp(argv[1], "two words") || *argv[2] ||
        strcmp(argv[3], "C:\\tail\\") || strcmp(argv[4], "a\"b")) {
        int i;
        fprintf(stderr, "Argument round-trip failed: argc=%d\n", argc);
        for (i = 0; i < argc; ++i) fprintf(stderr, "[%s]\n", argv[i]);
        return 1;
    }
    puts("argument round-trip OK");
    return 0;
}
