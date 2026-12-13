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
/* plot.h -- scatter, line, histogram: drawn by the twoway code of
 * graph.c from v1.6.101 (see plot.c).
 */
#ifndef PSTATA_PLOT_H
#define PSTATA_PLOT_H

#include <stdio.h>
#include "cmd.h"

/* command handlers, registered in commands.c */
int do_scatter(Cmd *c);
int do_lineplot(Cmd *c);
int do_tsline(Cmd *c);
int do_kdensity(Cmd *c);
int do_histogram(Cmd *c);

#endif
