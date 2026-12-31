#pragma once
#include <stddef.h>
void *malloc(size_t);
void *calloc(size_t, size_t);
void *realloc(void *, size_t);
void free(void *);
_Noreturn void abort(void);
_Noreturn void exit(int);
char *getenv(const char *);
int _putenv_s(const char *, const char *);
static inline int setenv(const char *name, const char *value, int over) { return !over && getenv(name) ? 0 : _putenv_s(name, value); }
static inline int unsetenv(const char *name) { return _putenv_s(name, ""); }
int atoi(const char *);
double atof(const char *);
double strtod(const char *, char **);
long strtol(const char *, char **, int);
unsigned long strtoul(const char *, char **, int);
unsigned long long strtoull(const char *, char **, int);
int abs(int);
void qsort(void *, size_t, size_t, int (*)(const void *, const void *));
#define EXIT_SUCCESS 0
#define EXIT_FAILURE 1
