/*
 * hiveset -- offline Windows registry editor with real value types.
 *
 * hivexsh cannot write REG_SZ / REG_EXPAND_SZ / REG_MULTI_SZ reliably (its
 * `setval` value syntax only handles dwords properly, and it replaces every
 * value at a node), which made scripted driver swaps impossible. This talks to
 * libhivex directly instead.
 *
 * Build:
 *   clang -O2 -I/opt/homebrew/include hiveset.c -o hiveset \
 *         -L/opt/homebrew/Cellar/hivex/1.3.26/lib -lhivex
 *
 * Usage:
 *   hiveset <hive> get    <key> <name>
 *   hiveset <hive> set-sz <key> <name> <value>
 *   hiveset <hive> set-expand <key> <name> <value>
 *   hiveset <hive> set-multi <key> <name> <v1> [v2 ...]
 *   hiveset <hive> set-dword <key> <name> <0x1234|1234>
 *   hiveset <hive> set-bin <key> <name> <file>
 *   hiveset <hive> mkdir <key>
 *   hiveset <hive> del    <key> <name>
 *   hiveset <hive> ls     <key>
 *
 * <key> is a backslash path below the hive root, e.g.
 *   ControlSet001\Services\QCDX
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <hivex.h>

static hive_h *g_h;
static hive_node_h g_root;

static void die(const char *msg)
{
    fprintf(stderr, "hiveset: %s\n", msg);
    exit(1);
}

/* Resolve a backslash-separated path (leading backslashes ignored). */
static hive_node_h resolve(const char *path)
{
    hive_node_h node = g_root;
    char buf[1024];
    char *save = NULL, *tok;

    snprintf(buf, sizeof(buf), "%s", path);
    for (tok = strtok_r(buf, "\\", &save); tok; tok = strtok_r(NULL, "\\", &save)) {
        if (*tok == 0) continue;
        hive_node_h child = hivex_node_get_child(g_h, node, tok);
        if (child == 0) {
            fprintf(stderr, "hiveset: no such subkey '%s' under path\n", tok);
            exit(2);
        }
        node = child;
    }
    return node;
}


/* Same as resolve(), but creates missing components. */
static hive_node_h resolve_create(const char *path)
{
    hive_node_h node = g_root;
    char buf[1024];
    char *save = NULL, *tok;

    snprintf(buf, sizeof(buf), "%s", path);
    for (tok = strtok_r(buf, "\\", &save); tok; tok = strtok_r(NULL, "\\", &save)) {
        hive_node_h child;
        if (*tok == 0) continue;
        child = hivex_node_get_child(g_h, node, tok);
        if (child == 0) {
            child = hivex_node_add_child(g_h, node, tok);
            if (child == 0) die("hivex_node_add_child failed");
        }
        node = child;
    }
    return node;
}

/* libhivex stores REG_SZ/REG_EXPAND_SZ/REG_MULTI_SZ as raw UTF-16LE bytes,
 * so UTF-8 has to be converted before it goes in (passing UTF-8 straight
 * through produces byte-paired mojibake). */
static unsigned char *utf8_to_utf16le(const char *in, size_t *outlen)
{
    size_t cap = strlen(in) * 2 + 2, n = 0;
    unsigned char *out = malloc(cap);
    const unsigned char *p = (const unsigned char *)in;

    if (!out) return NULL;
    while (*p) {
        uint32_t cp;
        if (p[0] < 0x80)            { cp = p[0]; p += 1; }
        else if ((p[0] & 0xE0) == 0xC0) { cp = ((uint32_t)(p[0] & 0x1F) << 6)  | (p[1] & 0x3F); p += 2; }
        else if ((p[0] & 0xF0) == 0xE0) { cp = ((uint32_t)(p[0] & 0x0F) << 12) | ((uint32_t)(p[1] & 0x3F) << 6) | (p[2] & 0x3F); p += 3; }
        else                        { cp = ((uint32_t)(p[0] & 0x07) << 18) | ((uint32_t)(p[1] & 0x3F) << 12) |
                                            ((uint32_t)(p[2] & 0x3F) << 6) | (p[3] & 0x3F); p += 4; }
        if (cp >= 0x10000) {
            cp -= 0x10000;
            out[n++] = (unsigned char)(0xD8 | ((cp >> 18) & 0x03));
            out[n++] = (unsigned char)((cp >> 10) & 0xFF);
            out[n++] = (unsigned char)(0xDC | ((cp >> 8) & 0x03));
            out[n++] = (unsigned char)(cp & 0xFF);
        } else {
            out[n++] = (unsigned char)(cp & 0xFF);
            out[n++] = (unsigned char)((cp >> 8) & 0xFF);
        }
        if (n + 4 > cap) { cap *= 2; out = realloc(out, cap); if (!out) return NULL; }
    }
    /* REG_SZ / REG_EXPAND_SZ are counted by DataLength, not by a NUL, so the
     * terminator MUST be part of the value: without it Windows keeps reading
     * the bytes that follow the cell and every stored path grows garbage
     * (e.g. "odinKmdod" + "ICEID"), which makes IopLoadDriver fail with
     * STATUS_DRIVER_UNABLE_TO_LOAD. */
    out[n++] = 0;
    out[n++] = 0;
    *outlen = n;
    return out;
}

static void set_value(const char *key, const char *name, hive_type type,
                      const char *const *strs, int nstr, const void *raw, size_t rawlen)
{
    hive_node_h node = resolve(key);
    hive_set_value val;

    val.key = (char *)name;
    val.t = type;
    val.len = 0;
    val.value = NULL;

    if (type == hive_t_string || type == hive_t_expand_string) {
        {
            size_t l = 0;
            unsigned char *u = utf8_to_utf16le(strs[0], &l);
            if (!u) die("oom");
            val.len = l;
            val.value = (char *)u;
            if (hivex_node_set_value(g_h, node, &val, 0) < 0) {
                free(u);
                die("hivex_node_set_value failed");
            }
            free(u);
        }
    } else if (type == hive_t_multiple_strings) {
        /* Build the REG_MULTI_SZ payload by converting every string on its own:
         * utf8_to_utf16le() stops at the first NUL, so converting a pre-joined
         * UTF-8 block silently dropped every entry after the first one. */
        size_t total = 0;
        unsigned char *buf = NULL;
        int i;

        for (i = 0; i < nstr; i++) {
            size_t l = 0;
            unsigned char *u = utf8_to_utf16le(strs[i], &l);   /* l includes L"\0" */
            unsigned char *nb;
            if (!u) die("oom");
            nb = realloc(buf, total + l);
            if (!nb) { free(u); die("oom"); }
            buf = nb;
            memcpy(buf + total, u, l);
            total += l;
            free(u);
        }
        {
            unsigned char *nb = realloc(buf, total + 2);
            if (!nb) die("oom");
            buf = nb;
            buf[total] = 0; buf[total + 1] = 0;   /* extra L"\0" ends the list */
            total += 2;
        }
        val.len = total;
        val.value = (char *)buf;
        if (hivex_node_set_value(g_h, node, &val, 0) < 0) {
            free(buf);
            die("hivex_node_set_value (multi) failed");
        }
        free(buf);
    } else {
        val.len = rawlen;
        val.value = (char *)raw;
        if (hivex_node_set_value(g_h, node, &val, 0) < 0) {
            die("hivex_node_set_value failed");
        }
    }
}

int main(int argc, char **argv)
{
    const char *hive, *cmd, *key;
    int write = 0;
    int i;

    if (argc < 4) {
        fprintf(stderr, "usage: hiveset <hive> <cmd> <key> [args...]\n");
        return 1;
    }

    hive = argv[1];
    cmd = argv[2];
    key = argv[3];

    write = !(strcmp(cmd, "get") == 0 || strcmp(cmd, "ls") == 0);

    g_h = hivex_open(hive, write ? HIVEX_OPEN_WRITE : 0);
    if (!g_h) die("cannot open hive");
    g_root = hivex_root(g_h);

    if (strcmp(cmd, "get") == 0) {
        hive_node_h node = resolve(key);
        hive_value_h v = hivex_node_get_value(g_h, node, argv[4]);
        if (v == 0) { printf("(missing)\n"); hivex_close(g_h); return 1; }
        {
            hive_type t = hivex_value_type(g_h, v, NULL, NULL);
            if (t == hive_t_dword || t == hive_t_dword_be) {
                int32_t d = hivex_value_dword(g_h, v);
                printf("dword:0x%08x\n", (uint32_t)d);
            } else {
                char *s = hivex_value_string(g_h, v);
                if (s) { printf("%s\n", s); free(s); }
                else { printf("(binary)\n"); }
            }
        }
        hivex_close(g_h);
        return 0;
    }

    if (strcmp(cmd, "ls") == 0) {
        hive_node_h node = resolve(key);
        hive_value_h *vals = hivex_node_values(g_h, node);
        for (i = 0; vals && vals[i]; i++) {
            char *name = hivex_value_key(g_h, vals[i]);
            hive_type t = hivex_value_type(g_h, vals[i], NULL, NULL);
            if (t == hive_t_dword) {
                printf("%s = dword:0x%08x\n", name, (uint32_t)hivex_value_dword(g_h, vals[i]));
            } else {
                char *s = hivex_value_string(g_h, vals[i]);
                printf("%s = %s (type %d)\n", name, s ? s : "(binary)", (int)t);
                free(s);
            }
            free(name);
        }
        hivex_close(g_h);
        return 0;
    }

    if (strcmp(cmd, "sub") == 0) {
        hive_node_h node = resolve(key);
        hive_node_h *kids = hivex_node_children(g_h, node);
        for (i = 0; kids && kids[i]; i++) {
            char *name = hivex_node_name(g_h, kids[i]);
            printf("%s\n", name);
            free(name);
        }
        hivex_close(g_h);
        return 0;
    }

    if (strcmp(cmd, "mkdir") == 0) {
        resolve_create(key);
        if (hivex_commit(g_h, NULL, 0) < 0) die("commit failed");
        hivex_close(g_h);
        return 0;
    }

    if (strcmp(cmd, "delkey") == 0) {
        hive_node_h node = resolve(key);
        if (node == 0) die("no such key");
        if (hivex_node_delete_child(g_h, node) < 0) die("delete key failed");
        if (hivex_commit(g_h, NULL, 0) < 0) die("commit failed");
        hivex_close(g_h);
        return 0;
    }

    if (argc < 5) { fprintf(stderr, "need a value name\n"); return 1; }

    if (strcmp(cmd, "del") == 0) {
        hive_node_h node = resolve(key);
        hive_value_h v = hivex_node_get_value(g_h, node, argv[4]);
        if (v) {
            hive_set_value d = { (char *)argv[4], hive_t_none, 0, NULL };
            hivex_node_set_value(g_h, node, &d, 0);
        }
    } else if (strcmp(cmd, "set-sz") == 0) {
        const char *s[1] = { argv[5] };
        set_value(key, argv[4], hive_t_string, s, 1, NULL, 0);
    } else if (strcmp(cmd, "set-expand") == 0) {
        const char *s[1] = { argv[5] };
        set_value(key, argv[4], hive_t_expand_string, s, 1, NULL, 0);
    } else if (strcmp(cmd, "set-multi") == 0) {
        set_value(key, argv[4], hive_t_multiple_strings, (const char *const *)&argv[5], argc - 5, NULL, 0);
    } else if (strcmp(cmd, "set-bin") == 0) {
        FILE *f = fopen(argv[5], "rb");
        long n; unsigned char *buf;
        if (!f) die("cannot open binary file");
        fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
        buf = malloc(n ? n : 1);
        if (!buf) die("oom");
        if (n && fread(buf, 1, n, f) != (size_t)n) die("short read");
        fclose(f);
        set_value(key, argv[4], hive_t_binary, NULL, 0, buf, (size_t)n);
        free(buf);
    } else if (strcmp(cmd, "set-dword") == 0) {
        int32_t d = (int32_t)strtoul(argv[5], NULL, 0);
        set_value(key, argv[4], hive_t_dword, NULL, 0, &d, sizeof(d));
    } else {
        die("unknown command");
    }

    if (hivex_commit(g_h, NULL, 0) < 0) die("commit failed");
    hivex_close(g_h);
    return 0;
}
