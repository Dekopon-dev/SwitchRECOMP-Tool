/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* a line of an .ini: key=value, or a comment that starts with ; or # */
#ifndef SWR_INI_LINE_H
#define SWR_INI_LINE_H
#include "cpu.h"

/* takes the spaces off both ends, in place */
static inline char* ini_trim(char* s) {
  s += strspn(s, " \t");
  size_t length = strlen(s);
  while (length && strchr(" \t\r\n", s[length - 1]))
    s[--length] = 0;
  return s;
}

/* cuts a trimmed line in two. 0 when there's no key and value in it */
static inline int ini_split(char* line, char** value) {
  char* equals = strchr(line, '=');
  if (!equals || strchr(";#[", *line))
    return 0;
  *equals = 0;
  ini_trim(line);
  *value = ini_trim(equals + 1);
  return 1;
}
#endif
