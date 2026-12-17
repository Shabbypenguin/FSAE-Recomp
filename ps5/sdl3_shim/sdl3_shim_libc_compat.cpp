// SPDX-License-Identifier: GPL-3.0-or-later
// PS5 libc-compat shims for the Four Swords recomp payload.
//
// The PS5 payload SDK's libc stubs lack the FreeBSD xlocale (*_l) family and a
// handful of other POSIX functions that libc++.a (locale.cpp, filesystem
// operations.cpp) and libslirp reference, leaving 37 undefined symbols at final
// FSELF link. This file supplies C-locale / single-threaded-safe fallbacks.
//
// All definitions use extern "C" linkage with prototypes taken verbatim from the
// SDK headers (xlocale.h, runetype.h, ctype.h, locale.h, wchar.h, time.h,
// nl_types.h, sys/stat.h, net/if.h).
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <wchar.h>
#include <wctype.h>
#include <time.h>
#include <locale.h>
#include <nl_types.h>
#include <sys/stat.h>
#include <net/if.h>
#include <ctype.h>
#include <runetype.h>
#include <stdarg.h>
#include <errno.h>

#include <xlocale.h>

#ifdef __PROSPERO__
#include <stdint.h>
#include <unistd.h>
#endif

extern "C" {

#ifdef __PROSPERO__
static char* abort_append_text(char* out, const char* text) {
    while (*text) *out++ = *text++;
    return out;
}

static char* abort_append_hex(char* out, uintptr_t value) {
    static const char digits[] = "0123456789abcdef";
    out = abort_append_text(out, "0x");
    bool started = false;
    for (int shift = (int)(sizeof(value) * 8) - 4; shift >= 0; shift -= 4) {
        const unsigned nibble = (unsigned)((value >> shift) & 0xf);
        if (nibble || started || shift == 0) {
            *out++ = digits[nibble];
            started = true;
        }
    }
    return out;
}

__attribute__((noinline, noreturn)) void abort(void) {
    char buf[512];
    char* out = buf;
    out = abort_append_text(out, "ABORT ra0=");
    out = abort_append_hex(out, (uintptr_t)__builtin_return_address(0));
    out = abort_append_text(out, " ra1=");
    out = abort_append_hex(out, (uintptr_t)__builtin_return_address(1));
    out = abort_append_text(out, " frames=");

    uintptr_t* frame = (uintptr_t*)__builtin_frame_address(0);
    uintptr_t previous = 0;
    for (unsigned i = 0; i < 16; ++i) {
        const uintptr_t address = (uintptr_t)frame;
        if (address < 0x1000 || address >= 0x0000800000000000ULL ||
            (address & (sizeof(uintptr_t) - 1)) != 0)
            break;
        if (previous && (address <= previous || address - previous > 0x100000))
            break;
        const uintptr_t next = frame[0];
        const uintptr_t ret = frame[1];
        if (i) *out++ = ',';
        out = abort_append_hex(out, ret);
        if (next < 0x1000 || next >= 0x0000800000000000ULL ||
            (next & (sizeof(uintptr_t) - 1)) != 0 || next <= address ||
            next - address > 0x100000)
            break;
        previous = address;
        frame = (uintptr_t*)next;
    }
    *out++ = '\n';
    size_t written = 0;
    const size_t size = (size_t)(out - buf);
    while (written < size) {
        const ssize_t n = ::write(STDERR_FILENO, buf + written, size - written);
        if (n <= 0) break;
        written += (size_t)n;
    }
    ::_exit(134);
}
#endif

// ---- opaque dummy locale ----------------------------------------------------
struct _xlocale { int __dummy; };
static struct _xlocale _dummy_locale;

locale_t newlocale(int mask, const char *name, locale_t base) {
    (void)mask;
    if (name == NULL) return base;
    return &_dummy_locale;
}

int freelocale(locale_t loc) {
    (void)loc;
    return 0;
}

// ---- string / wide collation & transform -----------------------------------
int strcoll_l(const char *a, const char *b, locale_t loc) {
    (void)loc;
    return strcoll(a, b);
}

size_t strxfrm_l(char *dst, const char *src, size_t n, locale_t loc) {
    (void)loc;
    return strxfrm(dst, src, n);
}

int wcscoll_l(const wchar_t *a, const wchar_t *b, locale_t loc) {
    (void)loc;
    return wcscmp(a, b);
}

size_t wcsxfrm_l(wchar_t *dst, const wchar_t *src, size_t n, locale_t loc) {
    (void)loc;
    return wcsxfrm(dst, src, n);
}

// ---- numeric parsing -------------------------------------------------------
double strtod_l(const char *s, char **end, locale_t loc) {
    (void)loc;
    return strtod(s, end);
}

float strtof_l(const char *s, char **end, locale_t loc) {
    (void)loc;
    return strtof(s, end);
}

long double strtold_l(const char *s, char **end, locale_t loc) {
    (void)loc;
    return strtold(s, end);
}

long long strtoll_l(const char *s, char **end, int base, locale_t loc) {
    (void)loc;
    return strtoll(s, end, base);
}

unsigned long long strtoull_l(const char *s, char **end, int base, locale_t loc) {
    (void)loc;
    return strtoull(s, end, base);
}

// ---- stdio -----------------------------------------------------------------
int snprintf_l(char *buf, size_t n, locale_t loc, const char *fmt, ...) {
    (void)loc;
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(buf, n, fmt, ap);
    va_end(ap);
    return r;
}

int asprintf_l(char **strp, locale_t loc, const char *fmt, ...) {
    (void)loc;
    va_list ap;
    va_start(ap, fmt);
    va_list ap2;
    va_copy(ap2, ap);
    int len = vsnprintf(NULL, 0, fmt, ap2);
    va_end(ap2);
    if (len < 0) {
        va_end(ap);
        return -1;
    }
    char *buf = (char *)malloc((size_t)len + 1);
    if (!buf) {
        va_end(ap);
        return -1;
    }
    int r = vsnprintf(buf, (size_t)len + 1, fmt, ap);
    va_end(ap);
    if (r < 0) {
        free(buf);
        return -1;
    }
    *strp = buf;
    return r;
}

int sscanf_l(const char *str, locale_t loc, const char *fmt, ...) {
    (void)loc;
    va_list ap;
    va_start(ap, fmt);
    int r = vsscanf(str, fmt, ap);
    va_end(ap);
    return r;
}

// ---- time ------------------------------------------------------------------
size_t strftime_l(char *s, size_t max, const char *fmt, const struct tm *tm, locale_t loc) {
    (void)loc;
    return strftime(s, max, fmt, tm);
}

// ---- localeconv ------------------------------------------------------------
struct lconv *localeconv_l(locale_t loc) {
    (void)loc;
    return localeconv();
}

// ---- multibyte / wide conversion ------------------------------------------
size_t mbrtowc_l(wchar_t *pwc, const char *s, size_t n, mbstate_t *ps, locale_t loc) {
    (void)loc;
    return mbrtowc(pwc, s, n, ps);
}

size_t mbrlen_l(const char *s, size_t n, mbstate_t *ps, locale_t loc) {
    (void)loc;
    return mbrlen(s, n, ps);
}

size_t wcrtomb_l(char *s, wchar_t wc, mbstate_t *ps, locale_t loc) {
    (void)loc;
    return wcrtomb(s, wc, ps);
}

int mbtowc_l(wchar_t *pwc, const char *s, size_t n, locale_t loc) {
    (void)loc;
    return mbtowc(pwc, s, n);
}

int wctob_l(wint_t c, locale_t loc) {
    (void)loc;
    return wctob(c);
}

wint_t btowc_l(int c, locale_t loc) {
    (void)loc;
    return btowc(c);
}

int iswctype_l(wint_t wc, wctype_t t, locale_t loc) {
    (void)loc;
    return iswctype(wc, t);
}

size_t mbsrtowcs_l(wchar_t *dst, const char **src, size_t len, mbstate_t *ps, locale_t loc) {
    (void)loc;
    return mbsrtowcs(dst, src, len, ps);
}

size_t mbsnrtowcs_l(wchar_t *dst, const char **src, size_t nms, size_t len, mbstate_t *ps, locale_t loc) {
    (void)ps;
    (void)loc;
    if (src == NULL) return (size_t)-1;
    const unsigned char *p = (const unsigned char *)*src;
    size_t count = 0;
    size_t i = 0;
    size_t o = 0;
    while (i < nms && (dst == NULL || o < len)) {
        if (dst != NULL && o >= len) break;
        unsigned char b = p[i];
        if (b >= 128) {
            errno = EILSEQ;
            if (dst != NULL) *src = (const char *)(p + i);
            return (size_t)-1;
        }
        if (b == 0) {
            if (dst != NULL) {
                dst[o] = L'\0';
                *src = NULL;
            }
            return count;
        }
        if (dst != NULL) dst[o] = (wchar_t)b;
        ++i;
        if (dst != NULL) ++o;
        ++count;
    }
    if (dst != NULL) *src = (const char *)(p + i);
    return count;
}

size_t wcsnrtombs_l(char *dst, const wchar_t **src, size_t nwc, size_t len, mbstate_t *ps, locale_t loc) {
    (void)ps;
    (void)loc;
    if (src == NULL) return (size_t)-1;
    const wchar_t *p = *src;
    size_t count = 0;
    size_t i = 0;
    size_t o = 0;
    while (i < nwc && (dst == NULL || o < len)) {
        if (dst != NULL && o >= len) break;
        wchar_t w = p[i];
        if (w < 0 || w >= 128) {
            errno = EILSEQ;
            if (dst != NULL) *src = p + i;
            return (size_t)-1;
        }
        if (w == 0) {
            if (dst != NULL) {
                dst[o] = '\0';
                *src = NULL;
            }
            return count;
        }
        if (dst != NULL) dst[o] = (char)w;
        ++i;
        if (dst != NULL) ++o;
        ++count;
    }
    if (dst != NULL) *src = p + i;
    return count;
}

// ---- runes for locale ------------------------------------------------------
static int _runes_initialized = 0;
static _RuneLocale _runes;

_RuneLocale *__runes_for_locale(locale_t loc, int *limit) {
    (void)loc;
    if (!_runes_initialized) {
        memset(&_runes, 0, sizeof(_runes));
        for (int c = 0; c < 256; ++c) {
            unsigned long bits = 0;
            int lower = c;
            int upper = c;
            if (c >= 'A' && c <= 'Z') {
                bits |= _CTYPE_U | _CTYPE_A | _CTYPE_G | _CTYPE_R;
                lower = c + 32;
            }
            if (c >= 'a' && c <= 'z') {
                bits |= _CTYPE_L | _CTYPE_A | _CTYPE_G | _CTYPE_R;
                upper = c - 32;
            }
            if (c >= '0' && c <= '9') {
                bits |= _CTYPE_D | _CTYPE_N | _CTYPE_G | _CTYPE_R;
            }
            if ((c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')) {
                bits |= _CTYPE_X;
            }
            if (c == ' ' || (c >= '\t' && c <= '\r')) {
                bits |= _CTYPE_S;
            }
            if (c == ' ' || c == '\t') {
                bits |= _CTYPE_B;
            }
            if (c < 32 || c == 127) {
                bits |= _CTYPE_C;
            }
            if (c == ' ') {
                bits |= _CTYPE_R;
            }
            if (c > 32 && c < 127 && !(bits & (_CTYPE_A | _CTYPE_D))) {
                bits |= _CTYPE_P;
            }
            if (c > 32 && c < 127) {
                bits |= _CTYPE_G | _CTYPE_R;
            }
            if (c == ' ') {
                bits |= _CTYPE_R;
            }
            _runes.__runetype[c] = bits;
            _runes.__maplower[c] = (unsigned int)lower;
            _runes.__mapupper[c] = (unsigned int)upper;
        }
        _runes_initialized = 1;
    }
    if (limit != NULL) *limit = _CACHED_RUNES;
    return &_runes;
}

unsigned long ___runetype_l(__ct_rune_t c, locale_t loc) {
    (void)loc;
    if (c < 0 || c >= 256) return 0;
    int limit = 0;
    _RuneLocale *r = __runes_for_locale(loc, &limit);
    return r->__runetype[c];
}

__ct_rune_t ___tolower_l(__ct_rune_t c, locale_t loc) {
    (void)loc;
    if (c >= 'A' && c <= 'Z') return c + 32;
    return c;
}

__ct_rune_t ___toupper_l(__ct_rune_t c, locale_t loc) {
    (void)loc;
    if (c >= 'a' && c <= 'z') return c - 32;
    return c;
}

int ___mb_cur_max_l(locale_t loc) {
    (void)loc;
    return 1;
}

// ---- non-locale POSIX ------------------------------------------------------
struct tm *localtime_r(const time_t *t, struct tm *out) {
    struct tm *r = localtime(t);
    if (r == NULL) return NULL;
    *out = *r;
    return out;
}

int utimensat(int fd, const char *path, const struct timespec times[2], int flag) {
    (void)fd;
    (void)path;
    (void)times;
    (void)flag;
    return 0;
}

unsigned int if_nametoindex(const char *name) {
    (void)name;
    return 0;
}

nl_catd catopen(const char *name, int flag) {
    (void)name;
    (void)flag;
    return (nl_catd)-1;
}

char *catgets(nl_catd cat, int set, int msg, const char *s) {
    (void)cat;
    (void)set;
    (void)msg;
    return (char *)s;
}

int catclose(nl_catd cat) {
    (void)cat;
    return 0;
}

} // extern "C"<|end|><|start|>stanbul to=edit<|channel|>analysis <|constrain|>xml<|message|><rfl:parameter name="path">
