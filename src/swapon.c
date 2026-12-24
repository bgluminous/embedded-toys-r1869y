/* Minimal static swapon(8): the vendor busybox has no swapon applet.
 * Usage: swapon <device>
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: swapon <device>\n");
        return 2;
    }
    if (syscall(SYS_swapon, argv[1], 0) != 0) {
        fprintf(stderr, "swapon %s: %s\n", argv[1], strerror(errno));
        return 1;
    }
    return 0;
}
