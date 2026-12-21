#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <locale.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "../harness/psx.h"

#define LOC psx_locale()

static int cmp_int(const void *a, const void *b)
{
    int x = *(const int *)a, y = *(const int *)b;
    return (x > y) - (x < y);
}

PSX_CASE(libc_ctype, "isalnum,isalpha,isblank,iscntrl,isdigit,isgraph,islower,isprint,ispunct,isspace,isupper,isxdigit,tolower,toupper")
{
    PSX_CHECK(isalnum('a') && isalnum('7') && !isalnum('_'));
    PSX_CHECK(isalpha('Q') && !isalpha('1'));
    PSX_CHECK(isblank(' ') && isblank('\t') && !isblank('\n'));
    PSX_CHECK(iscntrl('\n') && iscntrl(0x7f) && !iscntrl('a'));
    PSX_CHECK(isdigit('0') && isdigit('9') && !isdigit('a'));
    PSX_CHECK(isgraph('!') && !isgraph(' '));
    PSX_CHECK(islower('z') && !islower('Z'));
    PSX_CHECK(isprint(' ') && isprint('~') && !isprint('\n'));
    PSX_CHECK(ispunct('!') && ispunct('~') && !ispunct('a') && !ispunct(' '));
    PSX_CHECK(isspace(' ') && isspace('\r') && isspace('\v') && !isspace('x'));
    PSX_CHECK(isupper('A') && !isupper('a'));
    PSX_CHECK(isxdigit('f') && isxdigit('F') && isxdigit('0') && !isxdigit('g'));
    PSX_CHECK(tolower('Q') == 'q' && tolower('q') == 'q' && tolower('1') == '1');
    PSX_CHECK(toupper('q') == 'Q' && toupper('Q') == 'Q' && toupper('-') == '-');
    return PSX_PASS;
}

PSX_CASE(libc_ctype_l, "isalnum_l,isalpha_l,isblank_l,iscntrl_l,isdigit_l,isgraph_l,islower_l,isprint_l,ispunct_l,isspace_l,isupper_l,isxdigit_l,tolower_l,toupper_l")
{
    PSX_CHECK(isalnum_l('a', LOC) && !isalnum_l('_', LOC));
    PSX_CHECK(isalpha_l('Q', LOC) && !isalpha_l('1', LOC));
    PSX_CHECK(isblank_l('\t', LOC) && !isblank_l('\n', LOC));
    PSX_CHECK(iscntrl_l('\n', LOC) && !iscntrl_l('a', LOC));
    PSX_CHECK(isdigit_l('5', LOC) && !isdigit_l('a', LOC));
    PSX_CHECK(isgraph_l('!', LOC) && !isgraph_l(' ', LOC));
    PSX_CHECK(islower_l('z', LOC) && !islower_l('Z', LOC));
    PSX_CHECK(isprint_l(' ', LOC) && !isprint_l('\n', LOC));
    PSX_CHECK(ispunct_l('!', LOC) && !ispunct_l('a', LOC));
    PSX_CHECK(isspace_l('\r', LOC) && !isspace_l('x', LOC));
    PSX_CHECK(isupper_l('A', LOC) && !isupper_l('a', LOC));
    PSX_CHECK(isxdigit_l('F', LOC) && !isxdigit_l('g', LOC));
    PSX_CHECK(tolower_l('Q', LOC) == 'q' && toupper_l('q', LOC) == 'Q');
    return PSX_PASS;
}

PSX_CASE(libc_mem, "memchr,memcmp,memcpy,memmove,memset")
{
    char a[16], b[16];
    memset(a, 'x', sizeof(a));
    PSX_CHECK(a[0] == 'x' && a[15] == 'x');
    memcpy(b, "0123456789abcdef", 16);
    PSX_CHECK(memcmp(b, "0123456789abcdef", 16) == 0);
    PSX_CHECK(memcmp(b, "0123456789abcdeg", 16) < 0);
    PSX_CHECK(memcmp("b", "a", 1) > 0);
    PSX_CHECK(memchr(b, '7', sizeof(b)) == &b[7]);
    PSX_CHECK(memchr(b, 'z', sizeof(b)) == NULL);
    memmove(b + 2, b, 8);
    PSX_CHECK(memcmp(b, "0101234567abcdef", 16) == 0);
    memmove(b, b + 4, 6);
    PSX_CHECK(memcmp(b, "234567", 6) == 0);
    return PSX_PASS;
}

PSX_CASE(libc_string, "strcat,strchr,strcmp,strcoll,strcpy,strcspn,strlen,strncat,strncmp,strncpy,strnlen,strpbrk,strrchr,strspn,strstr,strxfrm,stpcpy,stpncpy")
{
    char buf[32];
    PSX_CHECK(strlen("hello") == 5 && strlen("") == 0);
    PSX_CHECK(strnlen("hello", 3) == 3 && strnlen("hi", 10) == 2);
    PSX_CHECK(strcpy(buf, "ab") == buf && strcmp(buf, "ab") == 0);
    PSX_CHECK(strcat(buf, "cd") == buf && strcmp(buf, "abcd") == 0);
    PSX_CHECK(strncat(buf, "efgh", 2) == buf && strcmp(buf, "abcdef") == 0);
    volatile size_t two = 2;
    PSX_CHECK(strncpy(buf, "xyz", two) == buf && buf[0] == 'x' && buf[1] == 'y' && buf[2] == 'c');
    memset(buf, 'q', sizeof(buf));
    strncpy(buf, "ab", 6);
    PSX_CHECK(buf[2] == '\0' && buf[5] == '\0' && buf[6] == 'q');
    PSX_CHECK(strcmp("a", "b") < 0 && strcmp("b", "a") > 0 && strcmp("same", "same") == 0);
    PSX_CHECK(strncmp("abcx", "abcy", 3) == 0 && strncmp("abcx", "abcy", 4) < 0);
    PSX_CHECK(strcoll("a", "b") < 0 && strcoll("x", "x") == 0);
    PSX_CHECK(strchr("hello", 'l') == &"hello"[2] && strchr("hello", 'z') == NULL);
    PSX_CHECK(strrchr("hello", 'l') == &"hello"[3]);
    PSX_CHECK(strchr("hello", '\0') != NULL);
    PSX_CHECK(strstr("find the needle", "needle") != NULL && strstr("abc", "abd") == NULL);
    PSX_CHECK(strspn("aabbcc", "ab") == 4 && strcspn("hello", "l") == 2);
    PSX_CHECK(strpbrk("hello world", "ow") == &"hello world"[4]);
    char *end = stpcpy(buf, "stp");
    PSX_CHECK(end == buf + 3 && strcmp(buf, "stp") == 0);
    memset(buf, 'q', sizeof(buf));
    end = stpncpy(buf, "ab", 5);
    PSX_CHECK(end == buf + 2 && buf[4] == '\0' && buf[5] == 'q');
    char out[16];
    size_t need = strxfrm(out, "abc", sizeof(out));
    PSX_CHECK(need == 3 && strcmp(out, "abc") == 0);
    return PSX_PASS;
}

PSX_CASE(libc_string_alloc, "strdup,strndup,strerror,strerror_r,strtok,strtok_r")
{
    char *d = strdup("copy");
    PSX_REQUIRE(d != NULL);
    PSX_CHECK(strcmp(d, "copy") == 0);
    free(d);
    d = strndup("truncated", 5);
    PSX_REQUIRE(d != NULL);
    PSX_CHECK(strcmp(d, "trunc") == 0);
    free(d);
    PSX_CHECK(strerror(ENOENT) != NULL && strerror(ENOENT)[0] != '\0');
    char msg[64];
    PSX_CHECK(strerror_r(EINVAL, msg, sizeof(msg)) == 0 && msg[0] != '\0');
    PSX_CHECK(strerror_r(EINVAL, msg, 2) == ERANGE);

    char list[] = "a,b;c", *save = NULL;
    char *t1 = strtok_r(list, ",;", &save);
    char *t2 = strtok_r(NULL, ",;", &save);
    char *t3 = strtok_r(NULL, ",;", &save);
    PSX_CHECK(t1 && t2 && t3 && !strcmp(t1, "a") && !strcmp(t2, "b") && !strcmp(t3, "c"));
    PSX_CHECK(strtok_r(NULL, ",;", &save) == NULL);
    char words[] = " one  two ";
    char *w1 = strtok(words, " ");
    char *w2 = strtok(NULL, " ");
    PSX_CHECK(w1 && w2 && !strcmp(w1, "one") && !strcmp(w2, "two"));
    PSX_CHECK(strtok(NULL, " ") == NULL);
    return PSX_PASS;
}

PSX_CASE(libc_strings, "strcasecmp,strncasecmp")
{
    PSX_CHECK(strcasecmp("DuneOS", "duneos") == 0);
    PSX_CHECK(strcasecmp("a", "B") < 0 && strcasecmp("b", "A") > 0);
    PSX_CHECK(strncasecmp("DuneX", "duneY", 4) == 0);
    PSX_CHECK(strncasecmp("DuneX", "duneY", 5) != 0);
    return PSX_PASS;
}

PSX_CASE(libc_arith, "abs,labs,llabs,div,ldiv,lldiv")
{
    PSX_CHECK(abs(-4) == 4 && abs(4) == 4 && labs(-5L) == 5L);
    PSX_CHECK(llabs(-6000000000LL) == 6000000000LL);
    div_t q = div(17, 5);
    PSX_CHECK(q.quot == 3 && q.rem == 2);
    q = div(-17, 5);
    PSX_CHECK(q.quot == -3 && q.rem == -2);
    ldiv_t lq = ldiv(-17L, 5L);
    PSX_CHECK(lq.quot == -3L && lq.rem == -2L);
    lldiv_t llq = lldiv(9000000001LL, 3LL);
    PSX_CHECK(llq.quot == 3000000000LL && llq.rem == 1LL);
    return PSX_PASS;
}

PSX_CASE(libc_sort_search, "qsort,bsearch")
{
    int v[] = { 5, 3, 9, 1, 7, 2, 8 };
    qsort(v, 7, sizeof(v[0]), cmp_int);
    for (int i = 1; i < 7; i++) PSX_CHECK(v[i - 1] <= v[i]);
    int key = 7;
    int *hit = bsearch(&key, v, 7, sizeof(v[0]), cmp_int);
    PSX_CHECK(hit == &v[4]);
    key = 4;
    PSX_CHECK(bsearch(&key, v, 7, sizeof(v[0]), cmp_int) == NULL);
    return PSX_PASS;
}

PSX_CASE(libc_rand, "rand,srand,rand_r")
{
    srand(1);
    int first = rand();
    int second = rand();
    srand(1);
    PSX_CHECK(rand() == first && rand() == second);
    PSX_CHECK(first >= 0 && first <= RAND_MAX);
    unsigned int seed = 7, other = 7;
    int r1 = rand_r(&seed);
    PSX_CHECK(rand_r(&other) == r1 && seed == other);
    PSX_CHECK(r1 >= 0 && r1 <= RAND_MAX);
    return PSX_PASS;
}

PSX_CASE(libc_heap, "malloc,calloc,realloc,free")
{
    unsigned char *p = malloc(64);
    PSX_REQUIRE(p != NULL);
    memset(p, 0xa5, 64);
    unsigned char *q = realloc(p, 256);
    PSX_REQUIRE(q != NULL);
    PSX_CHECK(q[0] == 0xa5 && q[63] == 0xa5);
    free(q);
    unsigned char *z = calloc(16, 4);
    PSX_REQUIRE(z != NULL);
    for (int i = 0; i < 64; i++) PSX_CHECK(z[i] == 0);
    free(z);
    free(NULL);
    char *g = malloc(1);
    PSX_CHECK(g != NULL);
    free(g);
    return PSX_PASS;
}

static const psx_case_t *const s_cases[] = {
    &psx_d_libc_ctype,
    &psx_d_libc_ctype_l,
    &psx_d_libc_mem,
    &psx_d_libc_string,
    &psx_d_libc_string_alloc,
    &psx_d_libc_strings,
    &psx_d_libc_arith,
    &psx_d_libc_sort_search,
    &psx_d_libc_rand,
    &psx_d_libc_heap,
};

PSX_MAIN("posixts_libc", s_cases)
