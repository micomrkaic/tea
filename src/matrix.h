/* matrix.h -- tea's matrices: read-only copies of stored results.
 *
 * tea has no matrix language.  It has matrices as Stata's commands leave
 * them (e(b), e(V), r(gstats), e(trace), ...), a way to copy one under a
 * name, to list it, and to read an element in an expression.  See
 * matrix.c. */
#ifndef TEA_MATRIX_H
#define TEA_MATRIX_H
typedef struct TeaMat {
    char   name[48];           /* a user's name, or r(name) / e(name) */
    int    r, c;
    double *v;                 /* r*c, row-major */
    char  (*rn)[33];           /* r row names, or NULL */
    char  (*cn)[33];           /* c column names, or NULL */
    struct TeaMat *next;
} TeaMat;

/* store a copy under name, replacing one of that name */
void    tea_mat_set(const char *name, int r, int c, const double *v,
                    const char (*rn)[33], const char (*cn)[33]);
TeaMat *tea_mat_get(const char *name);       /* NULL if there is none */
void    tea_mat_drop(const char *name);
void    tea_mat_drop_family(char fam);       /* 'r' or 'e': the stored results */
void    tea_mat_drop_all(void);
TeaMat *tea_mat_first(void);                 /* to walk them: ->next */
#endif
