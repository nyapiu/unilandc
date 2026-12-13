#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include "uniland.h"

#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#ifdef _WIN32
#include <direct.h>
#include <shellapi.h>
#include <windows.h>
#else
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

/* Восстановленные функции стандартной библиотеки оригинала (uniland,
   uniland/builtins.py). Часть реализована нативно, часть — через уже
   существующий Python-мост, чтобы совпадала семантика re/zipfile/subprocess. */

static Value fail(const char *msg) {
    err_msg(msg);
    return v_null();
}

static Value failf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    g_err.set = 1;
    g_err.has_line = 0;
    g_err.is_exit = 0;
    vsnprintf(g_err.msg, sizeof(g_err.msg), fmt, ap);
    va_end(ap);
    return v_null();
}

static int need(int argc, int n, const char *name) {
    if (argc != n) {
        err_msgf("%s() expects %d argument(s), got %d", name, n, argc);
        return 0;
    }
    return 1;
}

static int need_range(int argc, int lo, int hi, const char *name, const char *form) {
    if (argc < lo || argc > hi) {
        err_msgf("%s() expects %s", name, form);
        return 0;
    }
    return 1;
}

static const char *arg_str(Value v, const char *name, int idx) {
    if (v.t == V_STR) return v.as.s->s;
    err_msgf("%s() argument %d must be a string", name, idx + 1);
    return NULL;
}

/* ------------------------------------------------------------------ */
/* Числа                                                               */
/* ------------------------------------------------------------------ */

static Value b_random_int(int argc, Value *argv) {
    if (!need(argc, 2, "random_int")) return v_null();
    BigInt *a = int_of(argv[0]);
    BigInt *b = int_of(argv[1]);
    if (!a || !b) {
        err_msg("random_int() expects numbers");
        return v_null();
    }
    int64_t av, bv;
    if (!bi_is_i64(a, &av) || !bi_is_i64(b, &bv)) return fail("random_int() range too large");
    if (av > bv) {
        int64_t t = av;
        av = bv;
        bv = t;
    }
    return v_int_i64(av + rand() % (bv - av + 1));
}

/* ------------------------------------------------------------------ */
/* Python-мост                                                         */
/* ------------------------------------------------------------------ */

static void py_lit(SB *b, Value v);

static void py_lit_list(SB *b, List *l) {
    sb_addch(b, '[');
    for (int i = 0; i < l->n; i++) {
        if (i) sb_adds(b, ", ");
        py_lit(b, l->items[i]);
    }
    sb_addch(b, ']');
}

static void py_lit(SB *b, Value v) {
    switch (v.t) {
    case V_NULL: sb_adds(b, "None"); return;
    case V_BOOL: sb_adds(b, v.as.b ? "True" : "False"); return;
    case V_INT: {
        char *s = bi_to_str(v.as.i);
        sb_adds(b, s);
        free(s);
        return;
    }
    case V_FLOAT: {
        char buf[64];
        snprintf(buf, sizeof buf, "%.17g", v.as.f);
        sb_adds(b, buf);
        return;
    }
    case V_STR: {
        int jerr = 0;
        char *s = json_dumps(v, -1, &jerr);
        if (s) {
            sb_adds(b, s);
            free(s);
        } else {
            sb_adds(b, "\"\"");
        }
        return;
    }
    case V_LIST: py_lit_list(b, v.as.l); return;
    default: sb_adds(b, "None"); return;
    }
}

static Value py_value(const char *code, const char *what) {
    Value out = v_null();
    char err[512];
    err[0] = 0;
    if (!py_eval(code, &out, err, sizeof err)) {
        err_msgf("%s: %s", what, err[0] ? err : "Python недоступен");
        return v_null();
    }
    if (g_err.set) return v_null();
    return out;
}

static Value py_stmt(const char *code, const char *what) {
    char err[512];
    err[0] = 0;
    if (!py_exec(code, err, sizeof err)) {
        err_msgf("%s: %s", what, err[0] ? err : "Python недоступен");
        return v_null();
    }
    return v_null();
}

/* ------------------------------------------------------------------ */
/* Регулярные выражения (семантика Python re)                          */
/* ------------------------------------------------------------------ */

static Value b_regex_match(int argc, Value *argv) {
    if (!need(argc, 2, "regex_match")) return v_null();
    SB c;
    sb_init(&c);
    sb_adds(&c, "(__import__('re').search(");
    py_lit(&c, argv[0]);
    sb_adds(&c, ", ");
    py_lit(&c, argv[1]);
    sb_adds(&c, ") is not None)");
    size_t n = 0;
    char *code = sb_take(&c, &n);
    Value r = py_value(code, "regex_match failed");
    free(code);
    return r;
}

static Value b_regex_findall(int argc, Value *argv) {
    if (!need(argc, 2, "regex_findall")) return v_null();
    SB c;
    sb_init(&c);
    sb_adds(&c, "__import__('re').findall(");
    py_lit(&c, argv[0]);
    sb_adds(&c, ", ");
    py_lit(&c, argv[1]);
    sb_adds(&c, ")");
    size_t n = 0;
    char *code = sb_take(&c, &n);
    Value r = py_value(code, "regex_findall failed");
    free(code);
    return r;
}

static Value b_regex_replace(int argc, Value *argv) {
    if (!need(argc, 3, "regex_replace")) return v_null();
    SB c;
    sb_init(&c);
    sb_adds(&c, "__import__('re').sub(");
    py_lit(&c, argv[0]);
    sb_adds(&c, ", ");
    py_lit(&c, argv[2]);
    sb_adds(&c, ", ");
    py_lit(&c, argv[1]);
    sb_adds(&c, ")");
    size_t n = 0;
    char *code = sb_take(&c, &n);
    Value r = py_value(code, "regex_replace failed");
    free(code);
    return r;
}

/* ------------------------------------------------------------------ */
/* Процессы                                                            */
/* ------------------------------------------------------------------ */

static Value b_system(int argc, Value *argv) {
    if (!need(argc, 1, "system")) return v_null();
    const char *cmd = arg_str(argv[0], "system", 0);
    if (!cmd) return v_null();
    SB c;
    sb_init(&c);
    sb_adds(&c,
            "(lambda r: {'stdout': r.stdout, 'stderr': r.stderr, "
            "'returncode': r.returncode})(__import__('subprocess').run(");
    py_lit(&c, argv[0]);
    sb_adds(&c, ", shell=True, capture_output=True, text=True))");
    size_t n = 0;
    char *code = sb_take(&c, &n);
    Value r = py_value(code, "Failed to execute command");
    free(code);
    return r;
}

/* ------------------------------------------------------------------ */
/* Файлы и папки                                                       */
/* ------------------------------------------------------------------ */

static Value b_copy_file(int argc, Value *argv) {
    if (!need(argc, 2, "copy_file")) return v_null();
    const char *src = arg_str(argv[0], "copy_file", 0);
    if (!src) return v_null();
    const char *dst = arg_str(argv[1], "copy_file", 1);
    if (!dst) return v_null();
    FILE *in = fopen(src, "rb");
    if (!in) return failf("Failed to copy file: %s", strerror(errno));
    FILE *out = fopen(dst, "wb");
    if (!out) {
        fclose(in);
        return failf("Failed to copy file: %s", strerror(errno));
    }
    char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, in)) > 0) {
        if (fwrite(buf, 1, n, out) != n) {
            fclose(in);
            fclose(out);
            remove(dst);
            return failf("Failed to copy file: %s", strerror(errno));
        }
    }
    int bad = ferror(in);
    fclose(in);
    if (fclose(out) != 0) bad = 1;
    if (bad) return failf("Failed to copy file: %s", strerror(errno));
    return v_null();
}

static Value b_rename_file(int argc, Value *argv) {
    if (!need(argc, 2, "rename_file")) return v_null();
    const char *src = arg_str(argv[0], "rename_file", 0);
    if (!src) return v_null();
    const char *dst = arg_str(argv[1], "rename_file", 1);
    if (!dst) return v_null();
    if (rename(src, dst) != 0) return failf("Failed to rename file: %s", strerror(errno));
    return v_null();
}

static Value b_file_info(int argc, Value *argv) {
    if (!need(argc, 1, "file_info")) return v_null();
    const char *path = arg_str(argv[0], "file_info", 0);
    if (!path) return v_null();
#ifdef _WIN32
    struct _stat64 st;
    if (_stat64(path, &st) != 0) return failf("file_info(): path does not exist: %s", path);
#else
    struct stat st;
    if (stat(path, &st) != 0) return failf("file_info(): path does not exist: %s", path);
#endif
#ifdef _WIN32
    int is_dir = (st.st_mode & _S_IFDIR) != 0;
#else
    int is_dir = S_ISDIR(st.st_mode) ? 1 : 0;
#endif
    Value m = v_map();
    map_set(m.as.m, "size", v_int_i64((int64_t)st.st_size));
    map_set(m.as.m, "is_dir", v_bool(is_dir));
    map_set(m.as.m, "is_file", v_bool(!is_dir));
    map_set(m.as.m, "modified", v_float((double)st.st_mtime));
    return m;
}

/* ------------------------------------------------------------------ */
/* Открыть в системном приложении                                      */
/* ------------------------------------------------------------------ */

static int shell_open(const char *target) {
#ifdef _WIN32
    HINSTANCE r = ShellExecuteA(NULL, "open", target, NULL, NULL, SW_SHOWNORMAL);
    return ((INT_PTR)r > 32) ? 0 : 1;
#else
    pid_t pid = fork();
    if (pid < 0) return 1;
    if (pid == 0) {
        execlp("xdg-open", "xdg-open", target, (char *)NULL);
        _exit(127);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) return 1;
    return (WIFEXITED(status) && WEXITSTATUS(status) == 0) ? 0 : 1;
#endif
}

static Value b_open_file(int argc, Value *argv) {
    if (!need(argc, 1, "open_file")) return v_null();
    const char *path = arg_str(argv[0], "open_file", 0);
    if (!path) return v_null();
    if (shell_open(path) != 0) return failf("Failed to open file: %s", path);
    return v_null();
}

static Value b_open_url(int argc, Value *argv) {
    if (!need(argc, 1, "open_url")) return v_null();
    const char *url = arg_str(argv[0], "open_url", 0);
    if (!url) return v_null();
    if (shell_open(url) != 0) return failf("Failed to open url: %s", url);
    return v_null();
}

/* ------------------------------------------------------------------ */
/* base64                                                              */
/* ------------------------------------------------------------------ */

static const char B64_ALPHABET[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static char *b64_encode(const unsigned char *data, size_t n, size_t *out_len) {
    size_t cap = ((n + 2) / 3) * 4;
    char *out = xmalloc(cap + 1);
    size_t o = 0;
    for (size_t i = 0; i < n; i += 3) {
        unsigned v = (unsigned)data[i] << 16;
        if (i + 1 < n) v |= (unsigned)data[i + 1] << 8;
        if (i + 2 < n) v |= (unsigned)data[i + 2];
        out[o++] = B64_ALPHABET[(v >> 18) & 63];
        out[o++] = B64_ALPHABET[(v >> 12) & 63];
        out[o++] = (i + 1 < n) ? B64_ALPHABET[(v >> 6) & 63] : '=';
        out[o++] = (i + 2 < n) ? B64_ALPHABET[v & 63] : '=';
    }
    out[o] = 0;
    if (out_len) *out_len = o;
    return out;
}

static int b64_decode(const char *src, unsigned char **out, size_t *out_len) {
    static int rev[256];
    static int ready = 0;
    if (!ready) {
        for (int i = 0; i < 256; i++) rev[i] = -1;
        for (int i = 0; i < 64; i++) rev[(unsigned char)B64_ALPHABET[i]] = i;
        ready = 1;
    }
    size_t n = strlen(src);
    char *clean = xmalloc(n + 1);
    size_t cn = 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == '\n' || c == '\r' || c == ' ' || c == '\t') continue;
        if (c == '=') break;
        if (rev[c] < 0) {
            free(clean);
            return 0;
        }
        clean[cn++] = (char)c;
    }
    if (cn % 4 == 1) {
        free(clean);
        return 0;
    }
    size_t pad = (4 - cn % 4) % 4;
    for (size_t i = 0; i < pad; i++) clean[cn++] = '=';
    size_t bytes = cn / 4 * 3;
    if (pad) bytes -= pad;
    unsigned char *buf = xmalloc(bytes ? bytes : 1);
    size_t o = 0;
    for (size_t i = 0; i < cn; i += 4) {
        int a = rev[(unsigned char)clean[i]];
        int b = rev[(unsigned char)clean[i + 1]];
        int c = clean[i + 2] == '=' ? 0 : rev[(unsigned char)clean[i + 2]];
        int d = clean[i + 3] == '=' ? 0 : rev[(unsigned char)clean[i + 3]];
        if (a < 0 || b < 0 || c < 0 || d < 0) {
            free(clean);
            free(buf);
            return 0;
        }
        unsigned v = ((unsigned)a << 18) | ((unsigned)b << 12) | ((unsigned)c << 6) | (unsigned)d;
        if (o < bytes) buf[o++] = (unsigned char)((v >> 16) & 0xFF);
        if (o < bytes) buf[o++] = (unsigned char)((v >> 8) & 0xFF);
        if (o < bytes) buf[o++] = (unsigned char)(v & 0xFF);
    }
    free(clean);
    *out = buf;
    *out_len = o;
    return 1;
}

static int utf8_ok(const unsigned char *s, size_t n) {
    size_t i = 0;
    while (i < n) {
        unsigned char c = s[i];
        size_t extra;
        if (c < 0x80) {
            i++;
            continue;
        } else if ((c & 0xE0) == 0xC0) {
            extra = 1;
        } else if ((c & 0xF0) == 0xE0) {
            extra = 2;
        } else if ((c & 0xF8) == 0xF0) {
            extra = 3;
        } else {
            return 0;
        }
        if (i + extra >= n) return 0;
        for (size_t k = 1; k <= extra; k++) {
            if ((s[i + k] & 0xC0) != 0x80) return 0;
        }
        i += extra + 1;
    }
    return 1;
}

static Value b_base64_encode(int argc, Value *argv) {
    if (!need(argc, 1, "base64_encode")) return v_null();
    Value text = value_str(argv[0]);
    size_t len = 0;
    char *b64 = b64_encode((const unsigned char *)text.as.s->s, text.as.s->len, &len);
    return v_str_take(b64, len);
}

static Value b_base64_decode(int argc, Value *argv) {
    if (!need(argc, 1, "base64_decode")) return v_null();
    const char *src = arg_str(argv[0], "base64_decode", 0);
    if (!src) return v_null();
    unsigned char *buf = NULL;
    size_t n = 0;
    if (!b64_decode(src, &buf, &n)) return fail("base64_decode failed: invalid base64");
    if (!utf8_ok(buf, n)) {
        free(buf);
        return fail("base64_decode failed: invalid UTF-8");
    }
    return v_str_take((char *)buf, n);
}

static Value b_read_base64(int argc, Value *argv) {
    if (!need(argc, 1, "read_base64")) return v_null();
    const char *path = arg_str(argv[0], "read_base64", 0);
    if (!path) return v_null();
    FILE *f = fopen(path, "rb");
    if (!f) return failf("Failed to read file: %s", strerror(errno));
    SB b;
    sb_init(&b);
    char chunk[65536];
    size_t n;
    while ((n = fread(chunk, 1, sizeof chunk, f)) > 0) sb_add(&b, chunk, n);
    int bad = ferror(f);
    fclose(f);
    if (bad) return failf("Failed to read file: %s", strerror(errno));
    size_t raw = 0;
    char *data = sb_take(&b, &raw);
    size_t len = 0;
    char *out = b64_encode((const unsigned char *)data, raw, &len);
    free(data);
    return v_str_take(out, len);
}

static Value b_write_base64(int argc, Value *argv) {
    if (!need_range(argc, 2, 2, "write_base64", "(path, base64_string)")) return v_null();
    const char *path = arg_str(argv[0], "write_base64", 0);
    if (!path) return v_null();
    const char *src = arg_str(argv[1], "write_base64", 1);
    if (!src) return v_null();
    unsigned char *buf = NULL;
    size_t n = 0;
    if (!b64_decode(src, &buf, &n)) return fail("Failed to write file: invalid base64");
    FILE *f = fopen(path, "wb");
    if (!f) {
        free(buf);
        return failf("Failed to write file: %s", strerror(errno));
    }
    size_t w = n ? fwrite(buf, 1, n, f) : 0;
    free(buf);
    int bad = (w != n) || fclose(f) != 0;
    if (bad) return failf("Failed to write file: %s", strerror(errno));
    return v_null();
}

/* ------------------------------------------------------------------ */
/* Архивы (семантика Python zipfile/shutil)                            */
/* ------------------------------------------------------------------ */

static Value b_zip(int argc, Value *argv) {
    if (!need_range(argc, 2, 2, "zip", "(src, out_zip)")) return v_null();
    const char *out = arg_str(argv[1], "zip", 1);
    if (!out) return v_null();
    SB c;
    sb_init(&c);
    sb_adds(&c, "import zipfile as _z, os as _o\n_zf = _z.ZipFile(");
    py_lit(&c, argv[1]);
    sb_adds(&c, ", 'w', _z.ZIP_DEFLATED)\nfor _p in ");
    if (argv[0].t == V_LIST) {
        py_lit(&c, argv[0]);
    } else {
        sb_addch(&c, '[');
        py_lit(&c, argv[0]);
        sb_addch(&c, ']');
    }
    sb_adds(&c,
            ":\n"
            "    if _o.path.isdir(_p):\n"
            "        _base = _o.path.dirname(_o.path.normpath(_p))\n"
            "        for _root, _dirs, _files in _o.walk(_p):\n"
            "            for _f in _files:\n"
            "                _full = _o.path.join(_root, _f)\n"
            "                _zf.write(_full, _o.path.relpath(_full, _base))\n"
            "    else:\n"
            "        _zf.write(_p, _o.path.basename(_p))\n"
            "_zf.close()\n");
    size_t n = 0;
    char *code = sb_take(&c, &n);
    Value r = py_stmt(code, "Failed to create zip");
    free(code);
    return r;
}

static Value b_unzip(int argc, Value *argv) {
    if (!need_range(argc, 2, 2, "unzip", "(archive, dest_dir)")) return v_null();
    if (!arg_str(argv[0], "unzip", 0) || !arg_str(argv[1], "unzip", 1)) return v_null();
    SB c;
    sb_init(&c);
    sb_adds(&c, "import shutil as _s\n_s.unpack_archive(");
    py_lit(&c, argv[0]);
    sb_adds(&c, ", ");
    py_lit(&c, argv[1]);
    sb_adds(&c, ")\n");
    size_t n = 0;
    char *code = sb_take(&c, &n);
    Value r = py_stmt(code, "Failed to unzip");
    free(code);
    return r;
}

static Value b_zip_list(int argc, Value *argv) {
    if (!need(argc, 1, "zip_list")) return v_null();
    if (!arg_str(argv[0], "zip_list", 0)) return v_null();
    SB c;
    sb_init(&c);
    sb_adds(&c, "__import__('zipfile').ZipFile(");
    py_lit(&c, argv[0]);
    sb_adds(&c, ").namelist()");
    size_t n = 0;
    char *code = sb_take(&c, &n);
    Value r = py_value(code, "Failed to read zip");
    free(code);
    return r;
}

/* ------------------------------------------------------------------ */

static void def(Env *e, const char *name, NativeFn fn) {
    Func *f = xmalloc(sizeof(Func));
    f->name = name;
    f->nparams = 0;
    f->params = NULL;
    f->body = NULL;
    f->closure = NULL;
    f->native = fn;
    f->native_ctx = NULL;
    f->data = NULL;
    env_define_public(e, name, v_func(f), 0);
}

void stdx_install(Env *env) {
    /* восстановлено из uniland/builtins.py */
    def(env, "random_int", b_random_int);
    def(env, "regex_match", b_regex_match);
    def(env, "regex_findall", b_regex_findall);
    def(env, "regex_replace", b_regex_replace);
    def(env, "copy_file", b_copy_file);
    def(env, "rename_file", b_rename_file);
    def(env, "file_info", b_file_info);
    def(env, "open_file", b_open_file);
    def(env, "open_url", b_open_url);
    def(env, "zip", b_zip);
    def(env, "unzip", b_unzip);
    def(env, "zip_list", b_zip_list);
    def(env, "read_base64", b_read_base64);
    def(env, "write_base64", b_write_base64);
    def(env, "base64_encode", b_base64_encode);
    def(env, "base64_decode", b_base64_decode);
    def(env, "system", b_system);
}
