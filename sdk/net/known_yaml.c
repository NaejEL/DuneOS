/* known.yaml store — see <duneos/known_yaml.h>. */

#include "duneos/known_yaml.h"
#include "duneos/libdune.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

void known_yaml_copy_value(const char *src, char *dst, size_t dstsz)
{
    while (*src && isspace((unsigned char)*src)) src++;
    size_t len = strlen(src);
    while (len > 0 && isspace((unsigned char)src[len - 1])) len--;
    if (len >= 2 && src[0] == '"' && src[len - 1] == '"') {
        src++;
        len -= 2;
    }
    if (len >= dstsz) len = dstsz - 1;
    memcpy(dst, src, len);
    dst[len] = '\0';
}

int known_yaml_parse(char *buf, known_net_t *nets, int max)
{
    int count = 0;
    int open_entry = -1;
    char *line = buf;

    while (line && *line) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';

        char *p = line;
        while (*p && isspace((unsigned char)*p)) p++;
        if (*p && *p != '#') {
            if (strncmp(p, "- ssid:", 7) == 0) {
                open_entry = -1;
                if (count < max) {
                    known_yaml_copy_value(p + 7, nets[count].ssid,
                                          sizeof(nets[count].ssid));
                    nets[count].psk[0] = '\0';
                    if (nets[count].ssid[0]) open_entry = count++;
                }
            } else if (open_entry >= 0 && strncmp(p, "psk:", 4) == 0) {
                known_yaml_copy_value(p + 4, nets[open_entry].psk,
                                      sizeof(nets[open_entry].psk));
                open_entry = -1;
            }
        }

        line = nl ? nl + 1 : NULL;
    }
    return count;
}

int known_yaml_read(const char *path, char *buf, size_t bufsz)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;

    ssize_t n = read(fd, buf, bufsz - 1);
    close(fd);
    if (n <= 0) n = 0;
    buf[n] = '\0';
    return (int)n;
}

int known_yaml_load(const char *path, known_net_t *nets, int max)
{
    char buf[KNOWN_YAML_BUF_SIZE];
    int n = known_yaml_read(path, buf, sizeof(buf));
    if (n < 0) return -1;
    return n ? known_yaml_parse(buf, nets, max) : 0;
}

int known_yaml_merge_legacy(const char *path, known_net_t *nets, int *count,
                            int max)
{
    char buf[256];
    if (known_yaml_read(path, buf, sizeof(buf)) <= 0) return 0;

    char ssid[KNOWN_YAML_SSID_CAP] = "", psk[KNOWN_YAML_PSK_CAP] = "";
    char *line = buf;
    while (line && *line) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';

        char *p = line;
        while (*p && isspace((unsigned char)*p)) p++;
        if (*p && *p != '#') {
            if (strncmp(p, "ssid:", 5) == 0)
                known_yaml_copy_value(p + 5, ssid, sizeof(ssid));
            else if (strncmp(p, "password:", 9) == 0)
                known_yaml_copy_value(p + 9, psk, sizeof(psk));
        }

        line = nl ? nl + 1 : NULL;
    }

    if (!ssid[0] || *count >= max) return 0;
    for (int i = 0; i < *count; i++)
        if (strcmp(nets[i].ssid, ssid) == 0) return 0;

    memcpy(nets[*count].ssid, ssid, sizeof(ssid));
    memcpy(nets[*count].psk, psk, sizeof(psk));
    (*count)++;
    return 1;
}

static int emit(char *buf, size_t bufsz, size_t *o, const char *s, size_t len)
{
    if (len >= bufsz - *o) return -ENOSPC;
    memcpy(buf + *o, s, len);
    *o += len;
    return 0;
}

static int emit_str(char *buf, size_t bufsz, size_t *o, const char *s)
{
    return emit(buf, bufsz, o, s, strlen(s));
}

/* The one place the grammar is written. Quoting is added only where the
 * parser's trim would otherwise change the value. */
static int emit_value(char *buf, size_t bufsz, size_t *o, const char *v,
                      size_t len)
{
    int quote = len == 0 || isspace((unsigned char)v[0]) || v[0] == '"' ||
                isspace((unsigned char)v[len - 1]) || v[len - 1] == '"';
    int rc = 0;
    if (quote) rc = emit(buf, bufsz, o, "\"", 1);
    if (!rc) rc = emit(buf, bufsz, o, v, len);
    if (!rc && quote) rc = emit(buf, bufsz, o, "\"", 1);
    return rc;
}

int known_yaml_serialize(const known_net_t *nets, int n, char *buf,
                         size_t bufsz)
{
    if (n < 0 || (n > 0 && !nets) || !buf || bufsz == 0) return -EINVAL;
    if (n > KNOWN_YAML_MAX_NETS) return -ENOSPC;

    for (int i = 0; i < n; i++) {
        size_t sl = strnlen(nets[i].ssid, sizeof(nets[i].ssid));
        size_t pl = strnlen(nets[i].psk, sizeof(nets[i].psk));
        if (sl == 0 || sl >= sizeof(nets[i].ssid) || pl >= sizeof(nets[i].psk))
            return -EINVAL;
        if (strchr(nets[i].ssid, '\r') || strchr(nets[i].ssid, '\n') ||
            strchr(nets[i].psk, '\r') || strchr(nets[i].psk, '\n'))
            return -EINVAL;
    }

    size_t o = 0;
    int rc = emit_str(buf, bufsz, &o, "networks:\n");
    for (int i = 0; !rc && i < n; i++) {
        rc = emit_str(buf, bufsz, &o, "  - ssid: ");
        if (!rc) rc = emit_value(buf, bufsz, &o, nets[i].ssid,
                                 strlen(nets[i].ssid));
        if (!rc) rc = emit_str(buf, bufsz, &o, "\n    psk: ");
        if (!rc) rc = emit_value(buf, bufsz, &o, nets[i].psk,
                                 strlen(nets[i].psk));
        if (!rc) rc = emit_str(buf, bufsz, &o, "\n");
    }
    if (rc) return rc;
    if (o >= KNOWN_YAML_BUF_SIZE) return -ENOSPC;
    buf[o] = '\0';
    return (int)o;
}

int known_yaml_save(const char *path, const known_net_t *nets, int n,
                    char *buf, size_t bufsz)
{
    int len = known_yaml_serialize(nets, n, buf, bufsz);
    if (len < 0) return len;

    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -errno;
    ssize_t w = write(fd, buf, (size_t)len);
    int cr = close(fd);
    return (w == len && cr == 0) ? 0 : -EIO;
}

int known_yaml_store_save(const known_net_t *nets, int n, char *buf,
                          size_t bufsz)
{
    char path[KNOWN_YAML_PATH_CAP];
    int rc = known_yaml_store_write(known_yaml_store_locate(path, sizeof(path)),
                                    path);
    if (rc < 0) return rc;
    return known_yaml_save(path, nets, n, buf, bufsz);
}

int known_yaml_store_locate(char *out, size_t outsz)
{
    return duneos_data_path("wifi", "known.yaml", out, outsz);
}

int known_yaml_store_lookup(char *out, size_t outsz)
{
    return duneos_data_path_lookup("wifi", "known.yaml", out, outsz);
}

int known_yaml_store_write(int locate_rc, const char *data_path)
{
    if (locate_rc < 0) return locate_rc;
    if (locate_rc > 0 || !data_path || !data_path[0]) return -EINVAL;
    return 0;
}

const char *known_yaml_store_read(int locate_rc, const char *data_path, int i)
{
    if (known_yaml_store_write(locate_rc, data_path) == 0) {
        if (i == 0) return data_path;
        i--;
    }
    return i == 0 ? KNOWN_YAML_SEED_PATH : NULL;
}

int known_yaml_store_load(int locate_rc, const char *data_path,
                          known_net_t *nets, int max)
{
    const char *path;
    for (int i = 0; (path = known_yaml_store_read(locate_rc, data_path, i)); i++) {
        int n = known_yaml_load(path, nets, max);
        if (n >= 0) return n;
    }
    return -1;
}
