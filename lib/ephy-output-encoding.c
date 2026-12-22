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

static gboolean
is_ascii_alphanumeric (gunichar u)
{
  /* 0123456789 || A-Z || a-z */
  return (u >= 0x30 && u <= 0x39) || (u >= 0x41 && u <= 0x5A) || (u >= 0x61 && u <= 0x7A);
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
  while (*c) {
    gunichar u = g_utf8_get_char (c);
    if (is_ascii_alphanumeric (u))
      g_string_append_unichar (str, u);
    else
      g_string_append_printf (str, format, u);
    c = g_utf8_next_char (c);
  }

  return g_string_free_and_steal (str);
}

char *
ephy_encode_for_html_attribute (const char *input)
{
  /* &#x - HTML escape
   * % - printf format begins
   * 0 - pad with leading zeros
   * 2 - minimum field width
   * X - format as hex
   */
  return encode_all_except_alnum (input, "&#x%02" G_GINT32_MODIFIER "X;");
}

char *
ephy_encode_for_js_quoted_data_value (const char *input)
{
  /* \u - JavaScript escape
   * { } - represent entire Unicode codepoint (not a single UTF-16 character, so no need to think about surrogate pairs)
   * % - printf format begins
   * X - format as hex
   */
  return encode_all_except_alnum (input, "\\u{%" G_GINT32_MODIFIER "X}");
}
