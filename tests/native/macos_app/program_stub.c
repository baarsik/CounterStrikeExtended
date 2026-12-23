// Stands in for the game and the setup window. Reports what the entry program started.
#include <libgen.h>
#include <stdio.h>
#include <stdlib.h>

int main(int count, char** values) {
    printf("%s", basename(values[0]));
    for (int index = 1; index < count; ++index) {
        printf(" %s", values[index]);
    }
    const char* data = getenv("CSE_GAME_DATA_DIR");
    printf("|%s\n", data ? data : "");
    return 0;
}
