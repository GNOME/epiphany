/* -*- Mode: C; tab-width: 2; indent-tabs-mode: nil; c-basic-offset: 2 -*- */
/*
 *  Copyright © Red Hat Inc.
 *
 *  This file is part of Epiphany.
 *
 *  Epiphany is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, either version 3 of the License, or
 *  (at your option) any later version.
 *
 *  Epiphany is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with Epiphany.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "config.h"
#include "ephy-output-encoding.h"

#include <glib.h>

char *
ephy_encode_for_html (const char *input)
{
  GString *str = g_string_new (input);

  g_string_replace (str, "&", "&amp;", 0);
  g_string_replace (str, "<", "&lt;", 0);
  g_string_replace (str, ">", "&gt;", 0);
  g_string_replace (str, "\"", "&quot;", 0);
  g_string_replace (str, "'", "&#x27;", 0);
  g_string_replace (str, "/", "&#x2F;", 0);

  return g_string_free_and_steal (str);
}

char *
ephy_decode_html (const char *input)
{
  GString *str = g_string_new (input);

  g_string_replace (str, "&#x2F;", "/", 0);
  g_string_replace (str, "&#x27;", "'", 0);
  g_string_replace (str, "&quot;", "\"", 0);
  g_string_replace (str, "&gt;", ">", 0);
  g_string_replace (str, "&lt;", "<", 0);
  g_string_replace (str, "&amp;", "&", 0);

  return g_string_free_and_steal (str);
}

static char *
encode_all_except_alnum (const char *input,
                         const char *format)
{
  GString *str;
  const char *c = input;

  if (!g_utf8_validate (input, -1, NULL))
    return g_strdup ("");

  str = g_string_new (NULL);
  do {
    gunichar u = g_utf8_get_char (c);
    if (g_unichar_isalnum (u))
      g_string_append_unichar (str, u);
    else
      g_string_append_printf (str, format, u);
    c = g_utf8_next_char (c);
  } while (*c);

  return g_string_free_and_steal (str);
}

char *
ephy_encode_for_html_attribute (const char *input)
{
  return encode_all_except_alnum (input, "&#x%02x;");
}

char *
ephy_decode_html_attribute (const char *input)
{
  const char *p = input;
  gunichar u;
  GString *str;

  if (!g_utf8_validate (input, -1, NULL))
    return g_strdup (input);

  str = g_string_new (NULL);

  while (*p) {
    if (g_str_has_prefix (p, "&#x")) {
      const char *digits = p + 3;
      char *end;
      guint64 value;

      errno = 0;
      value = g_ascii_strtoull (digits, &end, 16);

      if (errno != ERANGE &&
          end != digits &&
          *end == ';' &&
          value <= 0x10FFFF &&
          !(value >= 0xD800 && value <= 0xDFFF) &&
          !g_unichar_isalnum ((gunichar)value)) {
        g_string_append_unichar (str, (gunichar)value);
        p = end + 1;
        continue;
      }
    }

    /* Not a valid escape: preserve this character literally. */
    u = g_utf8_get_char (p);
    g_string_append_unichar (str, u);
    p = g_utf8_next_char (p);
  }

  return g_string_free_and_steal (str);
}

char *
ephy_encode_for_js_quoted_data_value (const char *input)
{
  return encode_all_except_alnum (input, "\\u%04x");
}
