/* tea — tiny econometric assistant
 * Copyright (C) 2026 Mico Mrkaic
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * factor.h — Factor-variable resolution for command varlists.
 *
 * Stata factor-variable grammar:
 *
 *   i.var               discrete factor; one dummy column per non-base
 *                       level.  Base level defaults to the smallest
 *                       observed level (Stata default).
 *   ib<n>.var           same, but the base level is explicitly n.
 *   c.var               mark `var` as continuous (no expansion).  Mostly
 *                       useful inside # interactions where the default
 *                       interpretation would be discrete.
 *   ibn.var             no base level: a column for every level.
 *   ib(first).var  ib(last).var  ib(freq).var
 *                       base is the smallest, largest or most frequent
 *                       level.
 *   <n>.var  i<n>.var   the indicator of one level.
 *   A#B                 interaction.  Which cells become columns depends
 *                       on the rest of the model: a cell with some atoms
 *                       at base levels is left out when the term without
 *                       those atoms is in the model too (the constant
 *                       always is).  i.a#i.b alone leaves out only the
 *                       cell where both are at base; with i.a and i.b
 *                       in the model it keeps (K_A - 1) * (K_B - 1)
 *                       cells.  A bare name inside # is a factor:
 *                       a#b is i.a#i.b.
 *   A##B                main effects + interaction.  Equivalent to
 *                       "A B A#B".
 *
 * Levels and base levels are those of the estimation sample.
 *
 * Examples and their expansions (assume country has levels {1,2,3}
 * and year has levels {2010, 2011, 2012}):
 *
 *   i.country           → 2 columns: "2.country" "3.country"
 *   ib2.country         → 2 columns: "1.country" "3.country"
 *   c.gdp               → 1 column:  "gdp"  (just the variable itself)
 *   i.country#c.gdp     → 3 columns: "1.country#c.gdp" "2.country#c.gdp"
 *                         "3.country#c.gdp" — or the last 2 when gdp is
 *                         in the model as well
 *   i.country#i.year    → 8 columns, every cell but
 *                         "1.country#2010.year"; with i.country and
 *                         i.year in the model, the 4 cells
 *                         "2.country#2011.year" "2.country#2012.year"
 *                         "3.country#2011.year" "3.country#2012.year"
 *   i.country##c.gdp    → "2.country" "3.country" "gdp"
 *                         "2.country#c.gdp" "3.country#c.gdp"
 *
 * In each case the materialised columns are appended as TEMPORARY frame
 * columns and returned alongside their indices (same pattern as the
 * tsop module).  Caller is responsible for calling factor_drop_temps
 * before adding any new permanent variables, or before exiting the
 * command.
 *
 * Restrictions in v1.0:
 *   - i. requires the variable to be numeric.  For string panel IDs,
 *     use `encode` first.
 *   - Composition with TS-ops (e.g., i.country#c.L.gdp) is not yet
 *     supported in v1.0.  Users wanting this should manually create
 *     the lag with `gen L1_gdp = L.gdp` then use `i.country#c.L1_gdp`.
 *
 * The token detector `factor_is_factor_token` is used by the higher-
 * level varlist resolver to decide whether to dispatch a token here
 * versus to tsop or plain varlist_expand.
 */
#ifndef PSTATA_FACTOR_H
#define PSTATA_FACTOR_H

#include "dataset.h"
#include <stdbool.h>

/* Return true if `tok` looks like a factor-variable token.  Recognised
 * patterns:
 *   i.<name>      ib<digits>.<name>     c.<name>
 *   anything containing '#' between atoms of the above forms.
 *
 * NOT recognised (returns false): plain variable names, names starting
 * with 'L.' / 'F.' / 'D.' / 'S.' (those are TS-ops). */
bool factor_is_factor_token(const char *tok);

/* The varlist's plan: the terms that are in the model.  Which cells of
 * an interaction become columns depends on it (see factor.c), so the
 * caller resets the plan, registers every token of the varlist — factor
 * tokens with factor_plan_token, plain variables with factor_plan_plain
 * — and only then expands the factor tokens. */
void factor_plan_reset(void);
int  factor_plan_token(const char *token, const char **err);
void factor_plan_plain(const char *varname);

/* The frame variables a factor token reads (for working out the
 * sample).  Returns how many were written to vars, or -1 (*err set). */
int  factor_token_vars(Frame *f, const char *token, int *vars, int maxv, const char **err);

/* Expand a single factor-variable token into temp frame columns.
 *
 *   f         — frame (new numeric columns are appended)
 *   token     — one token of the varlist
 *   sample    — nobs flags: the rows the command will use, from which
 *               the levels and base levels are taken; NULL for all rows
 *   indices   — out: malloc'd array of column indices (caller frees).
 *               A term that is one continuous variable (c.x, or the x
 *               of i.a##c.x) yields the variable's own index and adds
 *               no column.
 *   n_temps   — out: number of temp columns added to f
 *               (caller MUST call factor_drop_temps(f, *n_temps))
 *   err       — out: error message on failure
 *
 * Returns the number of indices (>= 0), or -1 on error (nothing
 * appended to f). */
int factor_expand_token(Frame *f, const char *token, const char *sample,
                        int **indices, int *n_temps, const char **err);

/* The cells the last expansions left out as base levels ("1.firm",
 * "1b.firm", "0.big#0.late"): after estimation their coefficients read
 * as 0.  The list is that of the last estimation command. */
void factor_bases_reset(void);     /* a new command begins */
void factor_bases_commit(void);    /* this command posts coefficients */
int  factor_bases_count(void);
const char *factor_base_name(int i);

/* Which of several collinear columns are left out.  X is N x K, column
 * major; prio is the constant's column or -1; need is the number the
 * caller's rank says must go, or -1.  mode 0: the later column of a
 * collinear set (xtreg, areg, ivregress, logit, probit, poisson);
 * mode 1: the way regress chooses (see factor.c).  Returns the number
 * flagged in omitted[]. */
int tea_collinear_omit(const double *X, long N, int K, int prio, int need,
                       int mode, int *omitted);
/* regress with weights: X is the design before it is multiplied by
 * sqrt(w), w the weights (aweights already scaled to add up to N). */
int tea_collinear_omit_w(const double *X, const double *w, long N, int K, int prio,
                         int need, int *omitted);

/* Drop the last n_temps columns from f.  Mirrors tsop_drop_temps. */
void factor_drop_temps(Frame *f, int n_temps);

#endif
