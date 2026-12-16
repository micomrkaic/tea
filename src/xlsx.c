/* tea — tiny econometric assistant
 * Copyright (C) 2026 Mico Mrkaic
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Native .xlsx reader: no ssconvert, no gnumeric, works identically on
 * native builds and in the browser (WASM).  An xlsx file is a ZIP of
 * XML parts; we need exactly four: xl/workbook.xml (sheet names),
 * xl/_rels/workbook.xml.rels (name -> part path), xl/sharedStrings.xml,
 * and the chosen worksheet.  Cells are emitted as CSV to a temp file so
 * the whole downstream (firstrow naming, case(), cellrange slicing)
 * is byte-identical with the old ssconvert path.
 *
 * Handled cell types: shared strings (t="s", including <r> rich runs),
 * literal strings (t="str": the CACHED VALUE of a formula), inline
 * strings (t="inlineStr"), booleans (t="b" -> 1/0), and numbers (no t).
 * Formula bodies (<f>) are ignored in favor of the cached <v> — the
 * file carries the last evaluated values.  XML entities are decoded.
 */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#include "xlsx.h"

/* ---- little-endian readers -------------------------------------------- */
static unsigned rd16(const unsigned char *p){ return p[0] | (p[1]<<8); }
static unsigned long rd32(const unsigned char *p){
    return (unsigned long)p[0] | ((unsigned long)p[1]<<8)
         | ((unsigned long)p[2]<<16) | ((unsigned long)p[3]<<24);
}

/* ---- extract one member from the ZIP ---------------------------------- */
/* Returns malloc'd NUL-terminated buffer (out_len excludes the NUL), or
 * NULL if the member is absent.  Supports methods 0 (stored) and 8
 * (deflate), which covers every xlsx writer in practice. */
static unsigned char *zip_read(const unsigned char *zip, size_t zlen,
                               const char *member, size_t *out_len){
    if(zlen < 22) return NULL;
    /* find End Of Central Directory: scan back over a possible comment */
    long eocd = -1;
    size_t scan_from = zlen >= 22 + 65535 ? zlen - 22 - 65535 : 0;
    for(long i = (long)zlen - 22; i >= (long)scan_from; i--){
        if(zip[i]==0x50 && zip[i+1]==0x4b && zip[i+2]==0x05 && zip[i+3]==0x06){
            eocd = i; break; }
    }
    if(eocd < 0) return NULL;
    unsigned long nent = rd16(zip+eocd+10);
    unsigned long cdof = rd32(zip+eocd+16);
    size_t p = cdof;
    for(unsigned long e = 0; e < nent; e++){
        if(p + 46 > zlen || rd32(zip+p) != 0x02014b50ul) return NULL;
        unsigned method   = rd16(zip+p+10);
        unsigned long csz = rd32(zip+p+20);
        unsigned long usz = rd32(zip+p+24);
        unsigned nlen     = rd16(zip+p+28);
        unsigned xlen     = rd16(zip+p+30);
        unsigned clen     = rd16(zip+p+32);
        unsigned long lho = rd32(zip+p+42);
        if(nlen == strlen(member) && !memcmp(zip+p+46, member, nlen)){
            /* local header: name/extra lengths there can differ from CD */
            if(lho + 30 > zlen || rd32(zip+lho) != 0x04034b50ul) return NULL;
            unsigned lnl = rd16(zip+lho+26), lxl = rd16(zip+lho+28);
            size_t doff = lho + 30 + lnl + lxl;
            if(doff + csz > zlen) return NULL;
            unsigned char *out = malloc(usz + 1);
            if(!out) return NULL;
            if(method == 0){
                if(csz != usz){ free(out); return NULL; }
                memcpy(out, zip+doff, usz);
            } else if(method == 8){
                z_stream zs; memset(&zs, 0, sizeof zs);
                if(inflateInit2(&zs, -15) != Z_OK){ free(out); return NULL; }
                zs.next_in  = (unsigned char*)(zip+doff); zs.avail_in  = (unsigned)csz;
                zs.next_out = out;                        zs.avail_out = (unsigned)usz;
                int zrc = inflate(&zs, Z_FINISH);
                inflateEnd(&zs);
                if(zrc != Z_STREAM_END){ free(out); return NULL; }
            } else { free(out); return NULL; }
            out[usz] = 0;
            if(out_len) *out_len = usz;
            return out;
        }
        p += 46 + nlen + xlen + clen;
    }
    return NULL;
}

/* ---- tiny XML helpers -------------------------------------------------- */
/* find next occurrence of tag start "<name" at or after p (NUL-safe on
 * our NUL-terminated buffers; xlsx XML parts contain no interior NULs) */
static const char *xfind(const char *p, const char *tag){
    return p ? strstr(p, tag) : NULL;
}
/* attribute value inside the current tag (before '>'); returns malloc'd
 * copy or NULL */
static char *xattr(const char *tag_start, const char *name){
    const char *gt = strchr(tag_start, '>');
    if(!gt) return NULL;
    char pat[64]; snprintf(pat, sizeof pat, " %s=\"", name);
    const char *a = strstr(tag_start, pat);
    if(!a || a > gt) return NULL;
    a += strlen(pat);
    const char *e = strchr(a, '"');
    if(!e || e > gt) return NULL;
    char *out = malloc((size_t)(e-a)+1);
    if(!out) return NULL;
    memcpy(out, a, (size_t)(e-a)); out[e-a] = 0;
    return out;
}
/* decode XML entities in place */
static void xml_unescape(char *s){
    char *w = s;
    while(*s){
        if(*s == '&'){
            if(!strncmp(s,"&amp;",5)){ *w++='&'; s+=5; continue; }
            if(!strncmp(s,"&lt;",4)) { *w++='<'; s+=4; continue; }
            if(!strncmp(s,"&gt;",4)) { *w++='>'; s+=4; continue; }
            if(!strncmp(s,"&quot;",6)){ *w++='"'; s+=6; continue; }
            if(!strncmp(s,"&apos;",6)){ *w++='\''; s+=6; continue; }
            if(s[1]=='#'){
                long code = strtol(s+2, (char**)&s, s[2]=='x'||s[2]=='X' ? 16 : 10);
                if(*s==';') s++;
                if(code > 0 && code < 128) *w++ = (char)code;  /* ASCII */
                else { /* UTF-8 encode BMP code points */
                    if(code < 0x800){ *w++=(char)(0xC0|(code>>6)); *w++=(char)(0x80|(code&0x3F)); }
                    else if(code <= 0xFFFF){ *w++=(char)(0xE0|(code>>12)); *w++=(char)(0x80|((code>>6)&0x3F)); *w++=(char)(0x80|(code&0x3F)); }
                }
                continue;
            }
        }
        *w++ = *s++;
    }
    *w = 0;
}
/* concatenated text of all <t>...</t> inside [p, close_tag) — handles
 * plain <si><t> and rich-run <si><r><t>..</t></r><r>.. */
static char *xtext_all(const char *p, const char *end){
    size_t cap = 64, len = 0;
    char *out = malloc(cap); if(!out) return NULL; out[0]=0;
    const char *t = p;
    while((t = strstr(t, "<t")) && t < end){
        const char *tag_end = strchr(t, '>');
        if(!tag_end || tag_end > end) break;
        if(t[2] != '>' && t[2] != ' ' && t[2] != '/'){ t = tag_end; continue; }
        if(tag_end[-1] == '/'){ t = tag_end; continue; }       /* <t/> */
        const char *close = strstr(tag_end, "</t>");
        if(!close || close > end) break;
        size_t n = (size_t)(close - tag_end - 1);
        if(len + n + 1 > cap){ while(len+n+1>cap) cap*=2; out = realloc(out, cap); if(!out) return NULL; }
        memcpy(out+len, tag_end+1, n); len += n; out[len]=0;
        t = close + 4;
    }
    xml_unescape(out);
    return out;
}

/* ---- shared strings table --------------------------------------------- */
typedef struct { char **s; size_t n; } SST;
static void sst_load(const unsigned char *zip, size_t zlen, SST *sst){
    sst->s = NULL; sst->n = 0;
    size_t xl; unsigned char *xml = zip_read(zip, zlen, "xl/sharedStrings.xml", &xl);
    if(!xml) return;
    size_t cap = 64; sst->s = malloc(cap * sizeof(char*));
    const char *p = (const char*)xml;
    while((p = xfind(p, "<si"))){
        if(p[3] != '>' && p[3] != ' '){ p += 3; continue; }
        const char *close = strstr(p, "</si>");
        if(!close) close = (const char*)xml + xl;
        if(sst->n == cap){ cap *= 2; sst->s = realloc(sst->s, cap * sizeof(char*)); }
        sst->s[sst->n++] = xtext_all(p, close);
        p = close;
    }
    free(xml);
}
static void sst_free(SST *sst){
    for(size_t i = 0; i < sst->n; i++) free(sst->s[i]);
    free(sst->s);
}

/* ---- resolve a sheet name to its part path ---------------------------- */
/* empty wanted_name = first sheet.  Returns malloc'd "xl/worksheets/.." */
static char *sheet_part(const unsigned char *zip, size_t zlen,
                        const char *wanted_name){
    unsigned char *wb = zip_read(zip, zlen, "xl/workbook.xml", NULL);
    if(!wb) return NULL;
    char *rid = NULL;
    const char *p = (const char*)wb;
    while((p = xfind(p, "<sheet "))){
        char *nm = xattr(p, "name");
        if(nm) xml_unescape(nm);
        if(!wanted_name[0] || (nm && !strcmp(nm, wanted_name))){
            rid = xattr(p, "r:id");
            free(nm);
            break;
        }
        free(nm);
        p += 7;
    }
    free(wb);
    if(!rid) return NULL;
    unsigned char *rels = zip_read(zip, zlen, "xl/_rels/workbook.xml.rels", NULL);
    char *part = NULL;
    if(rels){
        const char *q = (const char*)rels;
        while((q = xfind(q, "<Relationship "))){
            char *id = xattr(q, "Id");
            if(id && !strcmp(id, rid)){
                char *tg = xattr(q, "Target");
                free(id);
                if(tg){
                    if(!strncmp(tg, "/xl/", 4)){        /* absolute */
                        part = strdup(tg+1);
                    } else {
                        part = malloc(strlen(tg)+4);
                        if(part){ strcpy(part, "xl/"); strcat(part, tg); }
                    }
                    free(tg);
                }
                break;
            }
            free(id);
            q += 14;
        }
        free(rels);
    }
    free(rid);
    return part;
}

/* ---- A1 column letters -> 0-based index ------------------------------- */
static int col_of_ref(const char *r){
    int c = 0;
    for(; *r >= 'A' && *r <= 'Z'; r++) c = c*26 + (*r - 'A' + 1);
    return c - 1;
}

/* forward decl from commands.c: CSV cell writer with RFC 4180 quoting */
void csv_quote_write_pub(FILE *fp, const char *s, char delim);
void csv_quote_write_text(FILE *fp, const char *s);

/* ---- the reader -------------------------------------------------------- */
int xlsx_to_csv(const char *xlsx_path, const char *sheet_name,
                const char *csv_path){
    FILE *f = fopen(xlsx_path, "rb");
    if(!f) return 601;
    fseek(f, 0, SEEK_END); long fl = ftell(f); fseek(f, 0, SEEK_SET);
    if(fl <= 0){ fclose(f); return 601; }
    unsigned char *zip = malloc((size_t)fl);
    if(!zip || fread(zip, 1, (size_t)fl, f) != (size_t)fl){
        free(zip); fclose(f); return 601; }
    fclose(f);

    char *part = sheet_part(zip, (size_t)fl, sheet_name ? sheet_name : "");
    if(!part){ free(zip); return 601; }          /* no such sheet */
    unsigned char *sx = zip_read(zip, (size_t)fl, part, NULL);
    free(part);
    if(!sx){ free(zip); return 601; }

    SST sst; sst_load(zip, (size_t)fl, &sst);
    free(zip);

    FILE *out = fopen(csv_path, "wb");
    if(!out){ free(sx); sst_free(&sst); return 603; }

    const char *p = (const char*)sx;
    while((p = xfind(p, "<row"))){
        if(p[4] != '>' && p[4] != ' '){ p += 4; continue; }
        const char *row_end = strstr(p, "</row>");
        const char *self_end = strchr(p, '>');
        int self_closed = self_end && self_end[-1] == '/';
        if(self_closed){ fputc('\n', out); p = self_end; continue; }
        if(!row_end) row_end = (const char*)sx + strlen((const char*)sx);
        int col = 0;
        const char *c = p;
        while((c = xfind(c, "<c ")) && c < row_end){
            const char *cend = strchr(c, '>');
            if(!cend || cend > row_end) break;
            char *ref = xattr(c, "r");
            int  tcol = ref ? col_of_ref(ref) : col;
            free(ref);
            for(; col < tcol; col++) fputc(',', out);   /* gap cells */
            if(col > 0 && tcol == 0){ /* malformed; ignore */ }
            char *ty = xattr(c, "t");
            char *val = NULL;
            int cell_closed = cend[-1] == '/';
            const char *cclose = cell_closed ? cend : strstr(cend, "</c>");
            if(!cclose || cclose > row_end) cclose = row_end;
            if(!cell_closed){
                if(ty && !strcmp(ty, "inlineStr")){
                    val = xtext_all(cend, cclose);
                } else {
                    const char *v = strstr(cend, "<v>");
                    if(v && v < cclose){
                        const char *ve = strstr(v, "</v>");
                        if(ve && ve <= cclose){
                            size_t n = (size_t)(ve - v - 3);
                            val = malloc(n+1);
                            if(val){ memcpy(val, v+3, n); val[n]=0; xml_unescape(val); }
                        }
                    }
                }
            }
            const char *text = "";
            char *resolved = NULL;
            /* is_text: the workbook says the cell is text (a shared, inline
             * or formula string).  It is written in quotes, and the reader
             * makes its column a string whatever the text looks like. */
            int is_text = 0;
            if(val){
                if(ty && !strcmp(ty, "s")){
                    long idx = strtol(val, NULL, 10);
                    if(idx >= 0 && (size_t)idx < sst.n && sst.s[idx]) text = sst.s[idx];
                    is_text = 1;
                } else if(ty && !strcmp(ty, "b")){
                    text = strcmp(val, "0") ? "1" : "0";
                } else if(ty && !strcmp(ty, "e")){
                    /* an error of the workbook, #N/A, #DIV/0!: a missing
                     * value, and the column stays a number.  (Until
                     * v1.6.104 the text of the error made the whole
                     * column a string.) */
                    text = "";
                } else {
                    text = val;    /* number, or t="str" cached formula value */
                    if(ty && (!strcmp(ty, "str") || !strcmp(ty, "inlineStr"))) is_text = 1;
                }
            }
            (void)resolved;
            if(col > 0) { /* separator handled by gap loop + here */ }
            if(tcol > 0 && col == tcol) { /* at target col */ }
            if(is_text) csv_quote_write_text(out, text);
            else csv_quote_write_pub(out, text, ',');
            col = tcol + 1;
            free(val); free(ty);
            c = cclose;
            /* peek: another cell in this row? then separator */
            const char *nx = xfind(c, "<c ");
            if(nx && nx < row_end) fputc(',', out);
        }
        fputc('\n', out);
        p = row_end;
    }
    fclose(out);
    free(sx);
    sst_free(&sst);
    return 0;
}

/* ======================================================================
 * Writer.  An .xlsx file is a ZIP holding five small XML parts; the one
 * that matters is the worksheet.  Each part is deflated with zlib and
 * laid down as a ZIP member, followed by the central directory.
 * ====================================================================== */

typedef struct { char *p; size_t n, cap; int oom; } XBuf;

static void xb_put(XBuf *b, const char *s, size_t len){
    if(b->oom) return;
    if(b->n + len + 1 > b->cap){
        size_t nc = b->cap ? b->cap * 2 : 1 << 16;
        while(nc < b->n + len + 1) nc *= 2;
        char *np = realloc(b->p, nc);
        if(!np){ b->oom = 1; return; }
        b->p = np; b->cap = nc;
    }
    memcpy(b->p + b->n, s, len);
    b->n += len;
    b->p[b->n] = 0;
}
static void xb_puts(XBuf *b, const char *s){ xb_put(b, s, strlen(s)); }

/* text content: escape the three XML specials and drop the control
 * characters XML 1.0 cannot carry (everything below 0x20 except tab,
 * newline and carriage return) */
static void xb_xml(XBuf *b, const char *s){
    for(; *s; s++){
        unsigned char ch = (unsigned char)*s;
        if(ch == '&') xb_puts(b, "&amp;");
        else if(ch == '<') xb_puts(b, "&lt;");
        else if(ch == '>') xb_puts(b, "&gt;");
        else if(ch == '"') xb_puts(b, "&quot;");
        else if(ch < 0x20 && ch != '\t' && ch != '\n' && ch != '\r') continue;
        else xb_put(b, s, 1);
    }
}

/* column index -> letters: 0 -> A, 25 -> Z, 26 -> AA */
static void xl_col(int col, char *out){
    char tmp[8]; int n = 0;
    col += 1;
    while(col > 0){ int r = (col - 1) % 26; tmp[n++] = (char)('A' + r); col = (col - 1) / 26; }
    for(int i = 0; i < n; i++) out[i] = tmp[n - 1 - i];
    out[n] = 0;
}

/* shortest decimal text that reads back as exactly the same double */
static void xl_num(double x, char *out, size_t n){
    for(int prec = 15; prec <= 17; prec++){
        snprintf(out, n, "%.*g", prec, x);
        if(strtod(out, NULL) == x) return;
    }
}

static void wr16(FILE *fp, unsigned v){ fputc(v & 0xff, fp); fputc((v >> 8) & 0xff, fp); }
static void wr32(FILE *fp, unsigned long v){ wr16(fp, (unsigned)(v & 0xffff)); wr16(fp, (unsigned)((v >> 16) & 0xffff)); }

typedef struct { const char *name; unsigned long crc, csz, usz, off; } ZEnt;

/* deflate `data` and append it to the archive as member `name` */
static int zip_add(FILE *fp, ZEnt *e, const char *name,
                   const char *data, size_t len){
    if(len > 0xfffffff0ul) return 1;             /* no ZIP64 here */
    uLong bound = deflateBound(NULL, (uLong)len) + 64;
    unsigned char *z = malloc(bound);
    if(!z) return 1;
    z_stream zs; memset(&zs, 0, sizeof zs);
    if(deflateInit2(&zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -15, 8,
                    Z_DEFAULT_STRATEGY) != Z_OK){ free(z); return 1; }
    zs.next_in = (Bytef *)(size_t)data; zs.avail_in = (uInt)len;
    zs.next_out = z;                    zs.avail_out = (uInt)bound;
    int zrc = deflate(&zs, Z_FINISH);
    unsigned long csz = zs.total_out;
    deflateEnd(&zs);
    if(zrc != Z_STREAM_END){ free(z); return 1; }

    e->name = name;
    e->crc  = crc32(crc32(0L, Z_NULL, 0), (const Bytef *)data, (uInt)len);
    e->csz  = csz;
    e->usz  = (unsigned long)len;
    e->off  = (unsigned long)ftell(fp);
    wr32(fp, 0x04034b50ul); wr16(fp, 20); wr16(fp, 0); wr16(fp, 8);
    wr16(fp, 0); wr16(fp, 0x21);                 /* 00:00, 1 Jan 1980 */
    wr32(fp, e->crc); wr32(fp, e->csz); wr32(fp, e->usz);
    wr16(fp, (unsigned)strlen(name)); wr16(fp, 0);
    fwrite(name, 1, strlen(name), fp);
    fwrite(z, 1, csz, fp);
    free(z);
    return ferror(fp) ? 1 : 0;
}

int xlsx_write(const char *xlsx_path, const char *sheet_name,
               long nrow, int ncol, XlsxCellFn cell, void *ctx){
    if(nrow > 1048576L || ncol > 16384) return 198;

    XBuf sh = {0};
    xb_puts(&sh, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
                 "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
                 "<sheetData>");
    char ref[24], colname[8], num[40];
    for(long r = 0; r < nrow; r++){
        snprintf(ref, sizeof ref, "<row r=\"%ld\">", r + 1);
        xb_puts(&sh, ref);
        for(int j = 0; j < ncol; j++){
            double x = 0; const char *t = NULL;
            int kind = cell(ctx, r, j, &x, &t);
            if(kind == XLSX_EMPTY) continue;
            xl_col(j, colname);
            snprintf(ref, sizeof ref, "<c r=\"%s%ld\"", colname, r + 1);
            xb_puts(&sh, ref);
            if(kind == XLSX_NUM){
                xl_num(x, num, sizeof num);
                xb_puts(&sh, "><v>"); xb_puts(&sh, num); xb_puts(&sh, "</v></c>");
            } else {
                xb_puts(&sh, " t=\"inlineStr\"><is><t xml:space=\"preserve\">");
                xb_xml(&sh, t ? t : "");
                xb_puts(&sh, "</t></is></c>");
            }
        }
        xb_puts(&sh, "</row>");
    }
    xb_puts(&sh, "</sheetData></worksheet>");
    if(sh.oom){ free(sh.p); return 603; }

    XBuf wb = {0};
    xb_puts(&wb, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
                 "<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" "
                 "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"
                 "<sheets><sheet name=\"");
    xb_xml(&wb, sheet_name && sheet_name[0] ? sheet_name : "Sheet1");
    xb_puts(&wb, "\" sheetId=\"1\" r:id=\"rId1\"/></sheets></workbook>");

    static const char TYPES[] =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
        "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
        "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
        "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
        "<Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/>"
        "<Override PartName=\"/xl/worksheets/sheet1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/>"
        "</Types>";
    static const char RELS[] =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
        "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"xl/workbook.xml\"/>"
        "</Relationships>";
    static const char WBRELS[] =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
        "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"worksheets/sheet1.xml\"/>"
        "</Relationships>";

    FILE *fp = fopen(xlsx_path, "wb");
    if(!fp || wb.oom){ if(fp) fclose(fp); free(sh.p); free(wb.p); return 603; }
    ZEnt ent[5]; int bad = 0;
    bad |= zip_add(fp, &ent[0], "[Content_Types].xml", TYPES, sizeof TYPES - 1);
    bad |= zip_add(fp, &ent[1], "_rels/.rels", RELS, sizeof RELS - 1);
    bad |= zip_add(fp, &ent[2], "xl/workbook.xml", wb.p, wb.n);
    bad |= zip_add(fp, &ent[3], "xl/_rels/workbook.xml.rels", WBRELS, sizeof WBRELS - 1);
    bad |= zip_add(fp, &ent[4], "xl/worksheets/sheet1.xml", sh.p, sh.n);
    free(sh.p); free(wb.p);
    if(bad){ fclose(fp); remove(xlsx_path); return 603; }

    unsigned long cd_off = (unsigned long)ftell(fp);
    for(int k = 0; k < 5; k++){
        wr32(fp, 0x02014b50ul); wr16(fp, 20); wr16(fp, 20); wr16(fp, 0); wr16(fp, 8);
        wr16(fp, 0); wr16(fp, 0x21);
        wr32(fp, ent[k].crc); wr32(fp, ent[k].csz); wr32(fp, ent[k].usz);
        wr16(fp, (unsigned)strlen(ent[k].name)); wr16(fp, 0); wr16(fp, 0);
        wr16(fp, 0); wr16(fp, 0); wr32(fp, 0);
        wr32(fp, ent[k].off);
        fwrite(ent[k].name, 1, strlen(ent[k].name), fp);
    }
    unsigned long cd_len = (unsigned long)ftell(fp) - cd_off;
    wr32(fp, 0x06054b50ul); wr16(fp, 0); wr16(fp, 0); wr16(fp, 5); wr16(fp, 5);
    wr32(fp, cd_len); wr32(fp, cd_off); wr16(fp, 0);
    int werr = ferror(fp);
    if(fclose(fp) != 0) werr = 1;
    if(werr){ remove(xlsx_path); return 603; }
    return 0;
}
