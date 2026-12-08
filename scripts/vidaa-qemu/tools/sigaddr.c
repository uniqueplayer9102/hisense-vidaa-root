/* Print the signal, code and faulting address from an ELF core file.
 *
 * Usage: sigaddr CORE
 * Reads NT_SIGINFO (and NT_PRSTATUS when present) from the PT_NOTE segment.
 * Handy when the kernel does not log an oops for a SIGBUS/SIGSEGV.
 */
#include <elf.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NT_SIGINFO 0x53494749

static unsigned long rd_word(const unsigned char *p)
{
    return (unsigned long)p[0] | ((unsigned long)p[1] << 8) |
           ((unsigned long)p[2] << 16) | ((unsigned long)p[3] << 24);
}

int main(int argc, char **argv)
{
    FILE *f;
    Elf32_Ehdr eh;
    Elf32_Phdr ph;
    int i;

    if (argc != 2) {
        fprintf(stderr, "usage: %s CORE\n", argv[0]);
        return 2;
    }
    f = fopen(argv[1], "rb");
    if (!f || fread(&eh, sizeof(eh), 1, f) != 1 ||
        memcmp(eh.e_ident, ELFMAG, SELFMAG) != 0) {
        fprintf(stderr, "sigaddr: not an ELF core\n");
        return 1;
    }

    for (i = 0; i < eh.e_phnum; i++) {
        unsigned long off = eh.e_phoff + (unsigned long)i * eh.e_phentsize;
        unsigned long pos, end;

        if (fseek(f, off, SEEK_SET) || fread(&ph, sizeof(ph), 1, f) != 1)
            break;
        if (ph.p_type != PT_NOTE)
            continue;
        pos = ph.p_offset;
        end = pos + ph.p_filesz;
        while (pos + 12 <= end) {
            unsigned char hdr[12];
            unsigned long namesz, descsz, type, name_pad, desc_pad;

            fseek(f, pos, SEEK_SET);
            if (fread(hdr, 1, 12, f) != 12)
                break;
            namesz = rd_word(hdr);
            descsz = rd_word(hdr + 4);
            type = rd_word(hdr + 8);
            name_pad = (namesz + 3) & ~3UL;
            desc_pad = (descsz + 3) & ~3UL;
            if (type == NT_SIGINFO && descsz >= 16) {
                unsigned char desc[128];
                if (descsz > sizeof(desc))
                    descsz = sizeof(desc);
                fseek(f, pos + 12 + name_pad, SEEK_SET);
                if (fread(desc, 1, descsz, f) == descsz) {
                    printf("SIGINFO signo=%lu code=%lu addr=0x%08lx\n",
                           rd_word(desc), rd_word(desc + 8),
                           rd_word(desc + 12));
                }
            }
            pos += 12 + name_pad + desc_pad;
        }
    }
    fclose(f);
    return 0;
}
