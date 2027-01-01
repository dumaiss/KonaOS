#include "kos.h"
#include "kos/app.h"
#include "kos/kres_konaos.h"

/** Expose distinguishable bytes from an exact or ordinary KRES open. */
static int report_resource(const char *label, const char *path)
{
    kres_container c;
    kres_resource resource;
    char word[5];
    int rc = path ? kres_open(&c, path, KRES_OPEN_READ) : app_open_self(&c);

    if (rc < 0) return rc;
    rc = kres_get(&c, "Z", &resource, KRES_OPEN_READ);
    if (!rc) {
        rc = kres_read_direct(&resource, word, 4);
        if (rc == 4) {
            word[4] = 0;
            printf("%s %s\r\n", label, word);
            rc = 0;
        }
        (void)kres_rclose(&resource);
    }
    (void)kres_close(&c);
    return rc;
}

/** Report startup context and exercise punctuation-preserving APP admission. */
int main(int argc, char **argv)
{
    char cwd[KOS_PATH_MAX];

    kres_install(&kres_io_konaos_read, 0);
    if (argc == 2 && !strcmp(argv[0], "resolve")) {
        struct app_extent extent;
        int status = 0;
        int rc = report_resource("ordinary KRES", argv[1]);

        if (!rc) rc = app_resolve(argv[1], &extent);
        if (!rc) rc = console_run_extent(argv[1], "self", extent.base, extent.length, &status);
        if (rc < 0) return 2;
        return status;
    }
    if (argc == 1 && !strcmp(argv[0], "self"))
        return report_resource("APP origin", 0) ? 2 : 0xFFFFu;
    if (getcwd(cwd, sizeof cwd) < 0) return 2;
    printf("guest: %s argc %u\r\n", cwd, argc);
    if (argc > 0) printf("guest arg: %s\r\n", argv[0]);
    if (kos_exec_origin(cwd, sizeof cwd) > 0)
        printf("guest source: %s\r\n", cwd);
    return 0xFFFFu;
}
