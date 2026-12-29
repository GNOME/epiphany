/* -*- Mode: C; tab-width: 2; indent-tabs-mode: nil; c-basic-offset: 2 -*- */
/*
 *  Copyright © 2026 Epiphany Developers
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

#include <glib.h>
#include <gtk/gtk.h>

#include "ephy-bookmarks-import.h"
#include "ephy-debug.h"
#include "ephy-file-helpers.h"
#include "ephy-shell.h"

static const char *chrome_bookmarks =
  "{ \"roots\": { \"bookmark_bar\": { \"type\": \"folder\", \"name\": \"Bar\", \"date_added\": \"1\", \"children\": ["
  "  { \"type\": \"url\", \"name\": \"A\", \"date_added\": \"1\", \"url\": \"https://chrome.example/a\" },"
  "  { \"type\": \"url\", \"name\": \"B\", \"date_added\": \"2\", \"url\": \"https://chrome.example/b\" },"
  "  { \"type\": \"url\", \"name\": \"C\", \"date_added\": \"3\", \"url\": \"https://chrome.example/c\" }"
  "] } } }";

static void
assert_bookmarked_once (EphyBookmarksManager *manager,
                        const char           *url)
{
  GSequence *bookmarks = ephy_bookmarks_manager_get_bookmarks (manager);
  GSequenceIter *iter;
  int count = 0;

  for (iter = g_sequence_get_begin_iter (bookmarks);
       !g_sequence_iter_is_end (iter);
       iter = g_sequence_iter_next (iter)) {
    if (g_strcmp0 (ephy_bookmark_get_url (g_sequence_get (iter)), url) == 0)
      count++;
  }

  g_assert_cmpint (count, ==, 1);
}

static void
test_import_from_chrome_twice (void)
{
  EphyBookmarksManager *manager = ephy_shell_get_bookmarks_manager (ephy_shell_get_default ());
  g_autofree char *filename = g_build_filename (ephy_profile_dir (), "Bookmarks", NULL);
  g_autoptr (GError) error = NULL;

  g_file_set_contents (filename, chrome_bookmarks, -1, &error);
  g_assert_no_error (error);

  for (int i = 0; i < 2; i++) {
    g_assert_true (ephy_bookmarks_import_from_chrome (manager, filename, &error));
    g_assert_no_error (error);

    assert_bookmarked_once (manager, "https://chrome.example/a");
    assert_bookmarked_once (manager, "https://chrome.example/b");
    assert_bookmarked_once (manager, "https://chrome.example/c");
  }
}

int
main (int   argc,
      char *argv[])
{
  g_autoptr (GError) error = NULL;
  int ret;

  gtk_test_init (&argc, &argv);

  ephy_debug_init ();

  if (!ephy_file_helpers_init (NULL, EPHY_FILE_HELPERS_TESTING_MODE | EPHY_FILE_HELPERS_ENSURE_EXISTS, &error))
    g_error ("Something wrong happened with ephy_file_helpers_init(): %s", error->message);

  _ephy_shell_create_instance (EPHY_EMBED_SHELL_MODE_TEST);
  g_application_register (G_APPLICATION (ephy_shell_get_default ()), NULL, &error);
  g_assert_no_error (error);

  g_test_add_func ("/src/bookmarks/ephy-bookmarks-import/chrome_twice",
                   test_import_from_chrome_twice);

  ret = g_test_run ();

  g_object_unref (ephy_shell_get_default ());
  ephy_file_helpers_shutdown ();

  return ret;
}
