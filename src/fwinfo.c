/* Prints the boot sections of a firmware file. Touches no hardware. */
#include "fw.h"

int main(int argc, char **argv)
{
    static FW_IMAGE fw;
    const char *error;
    ULONG total = 0, largest = 0;
    int i;

    if (argc != 2) {
        printf("usage: fwinfo <firmware file>\n");
        return 2;
    }
    error = FwLoad(argv[1], &fw);
    if (error != NULL) {
        printf("error: %s\n", error);
        return 1;
    }
    printf("version: %s\n", fw.version);
    printf("sections: %d (LMAC %d, UMAC %d, paging %d)\n", fw.count,
           fw.lmac_count, fw.umac_count, fw.paging_count);
    for (i = 0; i < fw.count; i++) {
        const FW_SECTION *s = &fw.section[i];

        printf("  %2d  address 0x%08lx  %7lu bytes\n", i, s->load_address,
               s->length);
        total += s->length;
        if (s->length > largest) {
            largest = s->length;
        }
    }
    printf("total %lu bytes, largest %lu bytes\n", total, largest);
    free(fw.raw);
    return 0;
}
