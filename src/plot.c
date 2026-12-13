/* tea — tiny econometric assistant
 * Copyright (C) 2026 Mico Mrkaic
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* plot.c -- scatter, line, histogram.
 *
 * From v1.6.101 these are drawn by the twoway code in graph.c, with all
 * its options: scatter and line are twoway graphs of one plot, and the
 * histogram is a plot of bars.  What is left here is what the three
 * commands have of their own: at the prompt (not in a do-file) the graph
 * is handed to a viewer. */
#include "plot.h"
#include "graph.h"
#include "interp.h"

extern int g_current_line;       /* 0 == interactive REPL */
int graph_single(Cmd *c, const char *kind);          /* graph.c */
int graph_histogram(Cmd *c);
int graph_kdensity(Cmd *c);
const char *graph_last_file(int *explicit_save);

/* interactive REPL only: hand the file to the OS viewer.  Never in
 * do-files, so batch runs and the test suite stay deterministic.  (The
 * browser build is told by graph.c that a plot landed.) */
static void view_last(Cmd *c)
{
#ifndef __EMSCRIPTEN__
    int explicit_save = 0;
    const char *fname = graph_last_file(&explicit_save);
    if (g_current_line == 0 && !explicit_save && fname[0] && !opt_present(c->options, "noview")) {
        char cmdbuf[600];
#ifdef __APPLE__
        snprintf(cmdbuf, sizeof cmdbuf, "open '%s' >/dev/null 2>&1 &", fname);
        if (system(cmdbuf) != 0) { /* viewer optional; ignore */ }
#else
        /* Pick a viewer, not an editor: xdg-open often routes SVG to
         * GIMP/Inkscape, which is hostile for a quick look.  Order:
         *   1. $TEA_VIEWER if set (user override, documented)
         *   2. lightweight image viewers
         *   3. a browser (renders SVG well)
         *   4. xdg-open as the last resort                          */
        const char *viewer = getenv("TEA_VIEWER");
        if (viewer && *viewer) {
            snprintf(cmdbuf, sizeof cmdbuf, "%s '%s' >/dev/null 2>&1 &", viewer, fname);
            if (system(cmdbuf) != 0) { /* ignore */ }
        } else {
            static const char *cands[] = { "eog", "feh", "ristretto", "xviewer",
                "sensible-browser", "x-www-browser", "firefox", "chromium",
                "xdg-open", NULL };
            for (int ci = 0; cands[ci]; ci++) {
                snprintf(cmdbuf, sizeof cmdbuf,
                         "command -v %s >/dev/null 2>&1", cands[ci]);
                if (system(cmdbuf) == 0) {
                    snprintf(cmdbuf, sizeof cmdbuf, "%s '%s' >/dev/null 2>&1 &",
                             cands[ci], fname);
                    if (system(cmdbuf) != 0) { /* ignore */ }
                    break;
                }
            }
        }
#endif /* __APPLE__ */
    }
#else
    (void)c;
#endif
}

/* scatter y1 [y2 ...] x [if] [in] [, the options of twoway] */
int do_scatter(Cmd *c)
{
    int rc = graph_single(c, "scatter");
    if (!rc) view_last(c);
    return rc;
}
/* line y1 [y2 ...] x [if] [in] [, sort and the options of twoway] */
int do_lineplot(Cmd *c)
{
    int rc = graph_single(c, "line");
    if (!rc) view_last(c);
    return rc;
}
/* tsline y1 [y2 ...] [if] [in]: line against the time variable of tsset */
int do_tsline(Cmd *c)
{
    int rc = graph_single(c, "tsline");
    if (!rc) view_last(c);
    return rc;
}
/* histogram var [if] [in] [, bin(#) width(#) start(#) discrete
 *                           density|fraction|frequency|percent normal ...] */
int do_histogram(Cmd *c)
{
    int rc = graph_histogram(c);
    if (!rc) view_last(c);
    return rc;
}
/* kdensity var [if] [in] [weight] [, kernel() bwidth() n() normal
 *                                    generate() at() nograph ...] */
int do_kdensity(Cmd *c)
{
    int rc = graph_kdensity(c);
    if (!rc && !opt_present(c->options, "nograph")) view_last(c);
    return rc;
}
