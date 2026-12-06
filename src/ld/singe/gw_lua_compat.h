/*
 * gw_lua_compat.h : fonctions de la libc dont Lua a besoin et que le firmware
 * n'exporte pas aux cores (ou qui sont des macros newlib dependant de tables
 * de donnees non exportees). Inclus de force (-include) dans les sources Lua
 * et dans le moteur Singe.
 */
#ifndef GW_LUA_COMPAT_H
#define GW_LUA_COMPAT_H

#include <stddef.h>
#include <string.h>
#include <ctype.h>

/* --- ctype : versions autonomes (les macros newlib lisent _ctype_) --------- */
#undef isdigit
#undef iscntrl
#undef ispunct
#undef isprint
#undef isgraph
#undef isalpha
#undef isalnum
#undef isspace
#undef isupper
#undef islower
#undef isxdigit
#undef tolower
#undef toupper
static inline int gwc_isdigit(int c)  { return c >= '0' && c <= '9'; }
static inline int gwc_isupper(int c)  { return c >= 'A' && c <= 'Z'; }
static inline int gwc_islower(int c)  { return c >= 'a' && c <= 'z'; }
static inline int gwc_isalpha(int c)  { return gwc_isupper(c) || gwc_islower(c); }
static inline int gwc_isalnum(int c)  { return gwc_isalpha(c) || gwc_isdigit(c); }
static inline int gwc_isspace(int c)  { return c == ' ' || (c >= '\t' && c <= '\r'); }
static inline int gwc_iscntrl(int c)  { return (c >= 0 && c < 32) || c == 127; }
static inline int gwc_isprint(int c)  { return c >= 32 && c < 127; }
static inline int gwc_isgraph(int c)  { return c > 32 && c < 127; }
static inline int gwc_ispunct(int c)  { return gwc_isgraph(c) && !gwc_isalnum(c); }
static inline int gwc_isxdigit(int c) { return gwc_isdigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
static inline int gwc_tolower(int c)  { return gwc_isupper(c) ? c + 32 : c; }
static inline int gwc_toupper(int c)  { return gwc_islower(c) ? c - 32 : c; }
#define isdigit  gwc_isdigit
#define iscntrl  gwc_iscntrl
#define ispunct  gwc_ispunct
#define isprint  gwc_isprint
#define isgraph  gwc_isgraph
#define isalpha  gwc_isalpha
#define isalnum  gwc_isalnum
#define isspace  gwc_isspace
#define isupper  gwc_isupper
#define islower  gwc_islower
#define isxdigit gwc_isxdigit
#define tolower  gwc_tolower
#define toupper  gwc_toupper

/* --- chaines ---------------------------------------------------------------- */
#define strcoll(a, b) strcmp((a), (b))
static inline char *gwc_strpbrk(const char *s, const char *accept)
{
    for (; *s; s++)
        if (strchr(accept, *s)) return (char *)s;
    return NULL;
}
#define strpbrk gwc_strpbrk
static inline size_t gwc_strcspn(const char *s, const char *reject)
{
    size_t n = 0;
    while (s[n] && !strchr(reject, s[n])) n++;
    return n;
}
#define strcspn gwc_strcspn

/* --- maths (double) : floor/ceil/fmod/sqrt + trigonometrie simple ---------- */
double gwm_floor(double x);
double gwm_ceil(double x);
double gwm_fmod(double a, double b);
double gwm_sqrt(double x);
double gwm_fabs(double x);
double gwm_sin(double x);
double gwm_cos(double x);
double gwm_tan(double x);
double gwm_atan2(double y, double x);
double gwm_exp(double x);
double gwm_log(double x);
double gwm_acos(double x);
double gwm_atan(double x);
#define floor gwm_floor
#define ceil  gwm_ceil
#define fmod  gwm_fmod
#define sqrt  gwm_sqrt
#define fabs  gwm_fabs

#endif
