/* tea — tiny econometric assistant
 * Copyright (C) 2026 Mico Mrkaic
 * SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TEA_XLSX_H
#define TEA_XLSX_H
/* Native xlsx -> CSV conversion (no external tools; works on WASM).
 * sheet_name: "" or NULL = first sheet.  Returns 0, or 601/603. */
int xlsx_to_csv(const char *xlsx_path, const char *sheet_name,
                const char *csv_path);

/* Native xlsx writer: one worksheet, numbers as numbers, text as inline
 * strings.  The caller describes the grid through a callback, asked
 * once per cell in row-major order:
 *     return XLSX_EMPTY                      nothing in this cell
 *     return XLSX_NUM  and set *num          a number
 *     return XLSX_STR  and set *str          UTF-8 text (valid until
 *                                            the next call)
 * Rows and columns are 0-based.  Returns 0, 603 when the file cannot
 * be written, or 198 when the grid exceeds what a worksheet holds
 * (1,048,576 rows by 16,384 columns). */
enum { XLSX_EMPTY = 0, XLSX_NUM = 1, XLSX_STR = 2 };
typedef int (*XlsxCellFn)(void *ctx, long row, int col,
                          double *num, const char **str);
int xlsx_write(const char *xlsx_path, const char *sheet_name,
               long nrow, int ncol, XlsxCellFn cell, void *ctx);
#endif
