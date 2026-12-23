#include "tassert.h"
#include "reboot_cli.h"

int main(void)
{
    reboot_args_t a;
    const char *bad;

    char *none[] = { "reboot" };
    CHECK_INT(reboot_parse(1, none, &a, &bad), 0);
    CHECK(!a.download && a.delay_s == 0);

    char *dl[] = { "reboot", "download" };
    CHECK_INT(reboot_parse(2, dl, &a, &bad), 0);
    CHECK(a.download);

    char *f[] = { "reboot", "-f" };
    CHECK_INT(reboot_parse(2, f, &a, &bad), 0);

    char *d2[] = { "reboot", "-d", "2" };
    CHECK_INT(reboot_parse(3, d2, &a, &bad), 0);
    CHECK_INT(a.delay_s, 2);

    char *d3f[] = { "reboot", "-fd3" };
    CHECK_INT(reboot_parse(2, d3f, &a, &bad), 0);
    CHECK_INT(a.delay_s, 3);

    char *dbad[] = { "reboot", "-d", "x" };
    CHECK_INT(reboot_parse(3, dbad, &a, &bad), 'd');
    CHECK_STR(bad, "x");

    char *dbig[] = { "reboot", "-d", "99999" };
    CHECK_INT(reboot_parse(3, dbig, &a, &bad), 'd');

    char *x[] = { "reboot", "-x" };
    CHECK_INT(reboot_parse(2, x, &a, &bad), 'x');
    CHECK(bad == NULL);

    char *foo[] = { "reboot", "foo" };
    CHECK_INT(reboot_parse(2, foo, &a, &bad), '-');
    CHECK_STR(bad, "foo");

    char *two[] = { "reboot", "download", "now" };
    CHECK_INT(reboot_parse(3, two, &a, &bad), '-');

    return t_report("test_reboot_cli");
}
