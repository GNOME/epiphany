/* -*- Mode: C; tab-width: 2; indent-tabs-mode: nil; c-basic-offset: 2 -*- */
/*
 *  Copyright © 2021 Red Hat Inc.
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

#pragma once

#include <glib.h>

G_BEGIN_DECLS

/* These functions implement the OWASP XSS prevention output encoding rules:
 * https://web.archive.org/web/20261001173224/https://cheatsheetseries.owasp.org/cheatsheets/Cross_Site_Scripting_Prevention_Cheat_Sheet.html#output-encoding-rules-summary
 * as they existed prior to https://github.com/OWASP/CheatSheetSeries/pull/2504,
 * which replaced the original rules with the rather unhelpful guidance
 * "use a library or framework."
 *
 * You must *carefully* read the older version of that document to safely inject
 * untrusted data into web content. Here be dragons.
 */

/* https://web.archive.org/web/20261001173224/https://cheatsheetseries.owasp.org/cheatsheets/Cross_Site_Scripting_Prevention_Cheat_Sheet.html#output-encoding-for-html-contexts */
char *ephy_encode_for_html                 (const char *input);

/* https://web.archive.org/web/20261001173224/https://cheatsheetseries.owasp.org/cheatsheets/Cross_Site_Scripting_Prevention_Cheat_Sheet.html#output-encoding-for-html-attribute-contexts */
char *ephy_encode_for_html_attribute       (const char *input);

/* https://web.archive.org/web/20261001173224/https://cheatsheetseries.owasp.org/cheatsheets/Cross_Site_Scripting_Prevention_Cheat_Sheet.html#output-encoding-for-javascript-contexts */
char *ephy_encode_for_js_quoted_data_value (const char *input);

G_END_DECLS
