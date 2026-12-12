/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_HTML_TEXT_H
#define PS5PCGL_HTML_TEXT_H
/* Store HTML -> plain UTF-8 text for the game descriptions (docs/GAME_DESCRIPTIONS.md section 3): Steam about_the_game,
 * GOG description.full/lead, Epic description/longDescription. Pure, no allocation, no IO, never logs (the text is
 * untrusted store data). Safe on truncated or hostile input: every scan is bounded by size and the first NUL, nothing
 * recurses, an unterminated tag/comment/quote ends the text. */
#include <stddef.h>
#define HTML_TEXT_FULL_MAX (16u*1024u)    /* a full description after conversion incl. NUL (longer: cut with "…") */
#define HTML_TEXT_SHORT_MAX 1024u         /* a short description incl. NUL (= STEAM_STORE_DESCRIPTION_MAX) */
/* Flags: HTML_TEXT_MULTILINE keeps the structure as line breaks (<br> one, <p>/<div>/<h1-6>/<ul>/<table>/<hr>... an empty
 * line, <li> a new line with "– "); without it every break is one space (a single line). */
enum {HTML_TEXT_MULTILINE=1};
/* Converts html[0..size) (stops earlier at a NUL) into out (always NUL-terminated when capacity > 0):
 *  - tags removed; <script>, <style>, <noscript>, <template>, <svg>, <video>, <audio>, <object>, <iframe>, <head>, <title>
 *    and comments removed with their content; images and other void elements leave nothing;
 *  - entities &amp; &lt; &gt; &quot; &apos; &nbsp; &#N; &#xH; and common typographic names decoded (unknown ones stay text,
 *    &shy; and zero-width code points dropped), never a control character or a surrogate; bullets (U+2022, U+25CF, U+25AA)
 *    become "–" (the UI font has no bullet glyph);
 *  - invalid UTF-8 bytes become '?', control bytes are dropped, every run of white space is one space, at most one empty
 *    line in a row, no spaces at line starts/ends, nothing leading or trailing;
 *  - longer than capacity-1 bytes: cut on a character boundary and ended with "…" (*truncated = 1; may be NULL).
 * Returns the output length in bytes. */
size_t html_text_convert(const char *html,size_t size,char *out,size_t capacity,unsigned flags,int *truncated);
/* 1 when s[0..n) is valid UTF-8 without control characters other than '\n' (what html_text_convert writes). */
int html_text_valid(const char *s,size_t n);
#endif
