/* -*- Mode: C; tab-width: 2; indent-tabs-mode: nil; c-basic-offset: 2; -*- */
/*
 *  Copyright © 2017, 2019 Igalia S.L.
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

#include "ephy-filters-manager.h"

#include <inttypes.h>

#include <gio/gio.h>

#include "ephy-debug.h"
#include "ephy-download.h"
#include "ephy-embed-shell.h"
#include "ephy-file-helpers.h"
#include "ephy-langs.h"
#include "ephy-prefs.h"
#include "ephy-settings.h"

#define ADBLOCK_FILTER_UPDATE_FREQUENCY 24 * 60 * 60 /* In seconds */
#define ADBLOCK_FILTER_UPDATE_FREQUENCY_METERED 28 * 24 * 60 * 60 /* In seconds */
#define ADBLOCK_FILTER_SIDECAR_FILE_SUFFIX ".filterinfo"
#define HUSH_RESOURCE_URI "resource:///org/gnome/epiphany/hush.json"

typedef struct _FilterInfo FilterInfo;

struct _EphyFiltersManager {
  GObject parent_instance;
  gboolean is_initialized;

  char *filters_dir;
  GHashTable *filter_infos;  /* (unowned char *identifier, owned FilterInfo) */
  WebKitUserContentFilter **filters; /* array of owned WebKitUserContentFilter * */
  size_t num_filters;
  gint64 update_time;
  guint64 generation; /* Changes whenever the contents of the filters list change. */
  guint update_timeout_id;
  GCancellable *cancellable;
  WebKitUserContentFilterStore *store;
  gboolean metered;
  GList *downloads; /* owned FilterJsonInfoAsyncData * */
};

G_DEFINE_FINAL_TYPE (EphyFiltersManager, ephy_filters_manager, G_TYPE_OBJECT)

typedef enum {
  PROP_FILTERS_DIR = 1,
  PROP_IS_INITIALIZED,
} EphyFiltersManagerProps;

static GParamSpec *object_properties[PROP_IS_INITIALIZED + 1] = { NULL, };

struct _FilterInfo {
  EphyFiltersManager *manager;
  char *identifier;      /* Lazily derived from source_uri. */
  char *source_uri;      /* Saved. */
  char *checksum;        /* Saved. */
  gint64 last_update;    /* Saved, seconds since the Epoch. */
  guint index;           /* Not saved. Index in the list of filters. */

  gboolean found : 1;    /* WebKitUserContentFilter found during lookup. */
  gboolean local : 1;    /* The source_uri is a local file URI. */
  gboolean is_resource : 1; /* The source_uri is a GResource URI. */
  gboolean done  : 1;    /* Filter setup done (successfully or errored). */
  gboolean apply_when_ads_allowed : 1; /* Apply even when ads are allowed. */
};

typedef struct {
  char *source_uri;
  gboolean apply_when_ads_allowed;
} FilterDefinition;

typedef struct {
  FilterInfo *self;
  char *checksum;
  gint64 last_update;
  gboolean update_last_update;
} FilterCompileData;

/* The "saved" fields from the struct above are stored as versioned sidecar
 * metadata files, using GVariant for serialization. An integer indicating
 * the version of the on-disk format is prepended to the data, and it must
 * be increased by 1 in the source code whenever the GVariant format below
 * changes.
 */
#define FILTER_INFO_VARIANT_VERSION ((uint32_t)2)
#define FILTER_INFO_VARIANT_FORMAT  "(usmsx)"

static void filter_info_setup_done (FilterInfo *self);

static void
filter_definition_free (FilterDefinition *self)
{
  g_free (self->source_uri);
  g_free (self);
}

static void
filter_compile_data_free (FilterCompileData *self)
{
  g_free (self->checksum);
  g_free (self);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC (FilterCompileData, filter_compile_data_free)

static void
filter_info_free (FilterInfo *self)
{
  self->manager = NULL;
  g_clear_pointer (&self->identifier, g_free);
  g_clear_pointer (&self->source_uri, g_free);
  g_clear_pointer (&self->checksum, g_free);
  g_free (self);
}

static GHashTable *
create_filter_infos_table (void)
{
  return g_hash_table_new_full (g_str_hash,
                                g_str_equal,
                                NULL,
                                (GDestroyNotify)filter_info_free);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC (FilterInfo, filter_info_free)

static void
filter_info_update_definition (FilterInfo       *self,
                               FilterDefinition *definition)
{
  g_assert (strcmp (self->source_uri, definition->source_uri) == 0);

  self->apply_when_ads_allowed = definition->apply_when_ads_allowed;
}

static FilterInfo *
filter_info_new (FilterDefinition   *definition,
                 EphyFiltersManager *manager)
{
  g_autoptr (FilterInfo) self = NULL;
  g_autofree char *scheme = NULL;

  g_assert (definition);
  g_assert (definition->source_uri);
  g_assert (manager);

  self = g_new0 (FilterInfo, 1);
  self->source_uri = g_strdup (definition->source_uri);
  self->last_update = G_MININT64;  /* Oldest possible time: never updated. */
  self->manager = manager;
  filter_info_update_definition (self, definition);

  scheme = g_uri_parse_scheme (definition->source_uri);

  if (g_strcmp0 (scheme, "resource") == 0) {
    self->is_resource = TRUE;
  } else if (g_strcmp0 (scheme, "file") == 0) {
    g_autoptr (GFile) source_file = g_file_new_for_uri (definition->source_uri);
    self->local = g_file_is_native (source_file);
  }

  return g_steal_pointer (&self);
}

static gboolean
filter_info_load_from_bytes (FilterInfo  *self,
                             GBytes      *data,
                             GError     **error)
{
  uint32_t saved_version = 0;
  g_autofree char *source_uri = NULL;
  g_autofree char *checksum = NULL;
  guint64 last_update = 0;

  g_autoptr (GVariantType) value_type = g_variant_type_new (FILTER_INFO_VARIANT_FORMAT);
  g_autoptr (GVariant) value = g_variant_ref_sink (g_variant_new_from_bytes (value_type, data, FALSE));

  if (!value) {
    g_set_error_literal (error,
                         G_IO_ERROR,
                         G_IO_ERROR_INVALID_ARGUMENT,
                         "Cannot decode GVariant from bytes");
    return FALSE;
  }

  if (!g_variant_is_of_type (value, value_type) ||
      !g_variant_is_normal_form (value) ||
      g_variant_get_size (value) != g_bytes_get_size (data)) {
    g_set_error_literal (error,
                         G_IO_ERROR,
                         G_IO_ERROR_INVALID_DATA,
                         "Invalid content filter metadata GVariant");
    return FALSE;
  }

  g_variant_get_child (value, 0, "u", &saved_version);
  if (saved_version != FILTER_INFO_VARIANT_VERSION) {
    g_set_error (error,
                 G_IO_ERROR,
                 G_IO_ERROR_INVALID_DATA,
                 "Attempted to decode content filter data GVariant with"
                 " format version %" PRIu32 " (expected %" PRIu32 ")",
                 saved_version,
                 FILTER_INFO_VARIANT_VERSION);
    return FALSE;
  }

  g_variant_get (value,
                 FILTER_INFO_VARIANT_FORMAT,
                 NULL,  /* Ignore the version, it has been checked already. */
                 &source_uri,
                 &checksum,
                 &last_update);

  if (!g_utf8_validate (source_uri, -1, NULL) ||
      !g_utf8_validate (checksum, -1, NULL)) {
    g_set_error_literal (error,
                         G_IO_ERROR,
                         G_IO_ERROR_INVALID_DATA,
                         "Content filter metadata contains invalid UTF-8");
    return FALSE;
  }

  if (strcmp (source_uri, self->source_uri) != 0) {
    g_set_error (error,
                 G_IO_ERROR,
                 G_IO_ERROR_INVALID_DATA,
                 "Attempted to decode content filter data GVariant with"
                 " wrong filter URI <%s> (expected <%s>)",
                 source_uri,
                 self->source_uri);
    return FALSE;
  }

  {
    gboolean valid_checksum = strlen (checksum) == 64;

    for (guint i = 0; valid_checksum && i < 64; i++)
      valid_checksum = g_ascii_isxdigit (checksum[i]);

    if (!valid_checksum) {
      g_set_error_literal (error,
                           G_IO_ERROR,
                           G_IO_ERROR_INVALID_DATA,
                           "Content filter metadata contains invalid checksum");
      return FALSE;
    }
  }

  /* All sanity checks passed. The "source_uri" member does not need to
   * be updated in the struct because at this point it is known to be the
   * same as in the sidecar metadata file, and the same applies to the
   * "identifier" field.
   */
  g_clear_pointer (&self->checksum, g_free);
  self->checksum = g_steal_pointer (&checksum);
  self->last_update = last_update;

  LOG ("Loaded metadata: uri=<%s>, identifier=%s, checksum=%s, last_update=%" G_GINT64_FORMAT,
       self->source_uri,
       self->identifier,
       self->checksum,
       self->last_update);

  return TRUE;
}

static char *
filter_info_identifier_for_source_uri (const char *source_uri)
{
  g_assert (source_uri);
  return g_compute_checksum_for_string (G_CHECKSUM_SHA256, source_uri, -1);
}

static const char *
filter_info_get_identifier (FilterInfo *self)
{
  g_assert (self);
  if (!self->identifier)
    self->identifier = filter_info_identifier_for_source_uri (self->source_uri);
  return self->identifier;
}

static GFile *
filter_info_get_sidecar_file (FilterInfo *self)
{
  g_autofree char *sidecar_filename = g_strconcat (filter_info_get_identifier (self),
                                                   ADBLOCK_FILTER_SIDECAR_FILE_SUFFIX,
                                                   NULL);
  return g_file_new_build_filename (self->manager->filters_dir, sidecar_filename, NULL);
}

static void
sidecar_bytes_loaded_cb (GFile        *file,
                         GAsyncResult *result,
                         GTask        *task)
{
  GError *error = NULL;
  FilterInfo *self = g_task_get_task_data (task);
  g_autoptr (GBytes) data = g_file_load_bytes_finish (file,
                                                      result,
                                                      NULL,  /* etag_out */
                                                      &error);
  if (data && filter_info_load_from_bytes (self, data, &error)) {
    g_task_return_boolean (task, TRUE);
  } else {
    g_task_return_error (task, error);
  }
  g_object_unref (task);
}

static void
filter_info_load_sidecar (FilterInfo          *self,
                          GCancellable        *cancellable,
                          GAsyncReadyCallback  callback,
                          void                *user_data)
{
  g_autoptr (GFile) sidecar_file = filter_info_get_sidecar_file (self);
  g_autofree char *sidecar_file_path = g_file_get_path (sidecar_file);
  GFileType file_type = g_file_query_file_type (sidecar_file,
                                                G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
                                                NULL);
  if (file_type != G_FILE_TYPE_REGULAR) {
    g_autoptr (GTask) task = NULL;
    int error_code;
    const char *message;

    if (file_type == G_FILE_TYPE_UNKNOWN) {
      error_code = G_IO_ERROR_NOT_FOUND;
      message = "File not found";
    } else {
      error_code = G_IO_ERROR_NOT_REGULAR_FILE;
      message = "Not a regular file";
    }

    task = g_task_new (NULL, cancellable, callback, user_data);
    g_task_set_source_tag (task, filter_info_load_sidecar);
    g_task_return_new_error (task,
                             G_IO_ERROR,
                             error_code,
                             "%s: %s",
                             sidecar_file_path,
                             message);
  } else {
    GTask *task = g_task_new (NULL,
                              cancellable,
                              callback,
                              user_data);
    g_autofree char *task_name = g_strconcat ("load sidecar file: ",
                                              sidecar_file_path,
                                              NULL);
    /* The FilterInfo itself as used async task data: it already contains
     * all the bits of information needed by the completion callback.
     */
    g_task_set_source_tag (task, filter_info_load_sidecar);
    g_task_set_task_data (task, self, NULL);
    g_task_set_name (task, task_name);
    g_file_load_bytes_async (sidecar_file,
                             g_task_get_cancellable (task),
                             (GAsyncReadyCallback)sidecar_bytes_loaded_cb,
                             task);
  }
}

static gboolean
filter_info_load_sidecar_finish (GAsyncResult  *result,
                                 GError       **error)
{
  return g_task_propagate_boolean (G_TASK (result), error);
}

static GBytes *
filter_info_get_data_as_bytes (FilterInfo *self)
{
  g_autoptr (GVariant) value = g_variant_ref_sink (g_variant_new (FILTER_INFO_VARIANT_FORMAT,
                                                                  FILTER_INFO_VARIANT_VERSION,
                                                                  self->source_uri,
                                                                  self->checksum,
                                                                  self->last_update));
  return g_variant_get_data_as_bytes (value);
}

static void
sidecar_contents_replaced_cb (GFile        *file,
                              GAsyncResult *result,
                              GTask        *task)
{
  GError *error = NULL;

  if (g_file_replace_contents_finish (file,
                                      result,
                                      NULL,  /* new_etag */
                                      &error)) {
    g_task_return_boolean (task, TRUE);
  } else {
    g_task_return_error (task, error);
  }

  g_object_unref (task);
}

static void
filter_info_save_sidecar (FilterInfo          *self,
                          GCancellable        *cancellable,
                          GAsyncReadyCallback  callback,
                          void                *user_data)
{
  g_autoptr (GBytes) data = filter_info_get_data_as_bytes (self);
  g_autoptr (GFile) sidecar_file = filter_info_get_sidecar_file (self);
  g_autofree char *task_name = g_strconcat ("save sidecar file: ",
                                            g_file_peek_path (sidecar_file),
                                            NULL);
  GTask *task = g_task_new (NULL, cancellable, callback, user_data);
  g_task_set_source_tag (task, filter_info_save_sidecar);
  g_task_set_name (task, task_name);

  LOG ("Saving metadata: uri=<%s>, identifier=%s, checksum=%s, last_update=%" G_GINT64_FORMAT,
       self->source_uri,
       self->identifier,
       self->checksum,
       self->last_update);

  /* Using G_FILE_CREATE_REPLACE_DESTINATION is needed to ensure that
   * different processes trying to write the same file replace its
   * contents atomically so there is no partially written data. If two
   * processes write the same file, the one which finishes writing later
   * "wins", but that is fine because both would have downloaded the
   * same rule set and their metadata files will only have a slightly
   * different (but very close) timestamp.
   */
  g_file_replace_contents_bytes_async (sidecar_file,
                                       data,
                                       NULL,   /* etag */
                                       FALSE,  /* make_backup */
                                       G_FILE_CREATE_PRIVATE | G_FILE_CREATE_REPLACE_DESTINATION,
                                       g_task_get_cancellable (task),
                                       (GAsyncReadyCallback)sidecar_contents_replaced_cb,
                                       task);
}

static gboolean
filter_info_save_sidecar_finish (GAsyncResult  *result,
                                 GError       **error)
{
  return g_task_propagate_boolean (G_TASK (result), error);
}

static GFile *
filter_info_get_source_file (FilterInfo *self)
{
  /* It is possible that different Epiphany processes try to download the
   * same ruleset file simultaneously. Using different file names ensures
   * that they do not step on each other toes when writing the downloaded
   * data to disk.
   */
  g_autofree char *filename = g_strdup_printf ("%s-%" G_PID_FORMAT ".json",
                                               filter_info_get_identifier (self),
                                               getpid ());
  return g_file_new_build_filename (self->manager->filters_dir, filename, NULL);
}

static gboolean
filter_info_needs_updating_from_source (const FilterInfo *self)
{
  gboolean ret;

  g_assert (self);

  if (!self->manager)
    return FALSE;

  /* For local files, check whether their modification time is newer
   * than the last update time saved for it.
   */
  if (self->local) {
    g_autoptr (GDateTime) modification_time = NULL;
    g_autoptr (GError) error = NULL;
    g_autoptr (GFile) source_file = g_file_new_for_uri (self->source_uri);
    g_autoptr (GFileInfo) info = g_file_query_info (source_file,
                                                    G_FILE_ATTRIBUTE_TIME_MODIFIED,
                                                    G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
                                                    NULL,
                                                    &error);
    if (!info) {
      g_warning ("Cannot get file modification time: %s", error->message);
      return TRUE;
    }

    modification_time = g_file_info_get_modification_date_time (info);
    return g_date_time_to_unix (modification_time) > self->last_update;
  }

  /*
   * For remote filters, check the time elapsed since the last fetch.
   *
   * Note that timestamps are signed; calculating (update time - last update)
   * can overflow. Instead find the point in time after which a filter should
   * have been last updated to be considered "recent enough" (that is, current
   * time minus the update frequency). Then a filter needs an update if its
   * last update was before that moment. Also check that the "recent enough"
   * time point can be calculated without underflowing beforehand.
   */
  if (!self->manager->metered)
    ret = (self->manager->update_time < ADBLOCK_FILTER_UPDATE_FREQUENCY) ||
          (self->last_update <= (self->manager->update_time - ADBLOCK_FILTER_UPDATE_FREQUENCY));
  else
    ret = (self->manager->update_time < ADBLOCK_FILTER_UPDATE_FREQUENCY_METERED) ||
          (self->last_update <= (self->manager->update_time - ADBLOCK_FILTER_UPDATE_FREQUENCY_METERED));

  return ret;
}

static void
file_removed_cb (GFile        *file,
                 GAsyncResult *result,
                 void         *user_data)
{
  g_autoptr (GError) error = NULL;

  g_assert (G_IS_FILE (file));
  g_assert (result);

  if (!g_file_delete_finish (file, result, &error) &&
      !g_error_matches (error, G_FILE_ERROR, G_FILE_ERROR_NOENT) &&
      !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    g_warning ("Cannot delete '%s': %s", g_file_peek_path (file), error->message);
}

static void
sidecar_saved_cb (GObject      *source_object,
                  GAsyncResult *result,
                  FilterInfo   *self)
{
  g_autoptr (GError) error = NULL;
  if (filter_info_save_sidecar_finish (result, &error)) {
    LOG ("Sidecar successfully saved for filter %s.",
         filter_info_get_identifier (self));
  } else if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
    g_warning ("Cannot save sidecar for filter %s: %s",
               filter_info_get_identifier (self),
               error->message);
  }
}

static void
set_filter (EphyFiltersManager      *manager,
            FilterInfo              *filter_info,
            WebKitUserContentFilter *filter)
{
  g_assert (filter_info->index < manager->num_filters);

  g_clear_pointer (&manager->filters[filter_info->index], webkit_user_content_filter_unref);
  manager->filters[filter_info->index] = filter;
  manager->generation++;
}

static void
filter_saved_cb (WebKitUserContentFilterStore *store,
                 GAsyncResult                 *result,
                 FilterCompileData            *data)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (WebKitUserContentFilter) filter = NULL;
  FilterInfo *self;

  g_assert (WEBKIT_IS_USER_CONTENT_FILTER_STORE (store));
  g_assert (result);
  g_assert (data);
  g_assert (data->self);

  self = data->self;

  filter = webkit_user_content_filter_store_save_finish (store, result, &error);
  if (filter) {
    LOG ("Filter %s compiled successfully.", filter_info_get_identifier (self));
    g_free (self->checksum);
    self->checksum = g_steal_pointer (&data->checksum);
    if (data->update_last_update)
      self->last_update = data->last_update;
    filter_info_save_sidecar (self,
                              self->manager->cancellable,
                              (GAsyncReadyCallback)sidecar_saved_cb,
                              self);
    set_filter (self->manager, self, g_steal_pointer (&filter));
  } else if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
    g_warning ("Filter %s <%s> cannot be compiled: %s.",
               filter_info_get_identifier (self), self->source_uri,
               error->message);
  }

  if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
    /* In either case, setting up this filter is done. */
    filter_info_setup_done (self);
  }
}

static void
filter_info_setup_load_file (FilterInfo *self,
                             GFile      *json_file)
{
  g_autofree char *checksum = NULL;
  g_autofree char *json_file_path = NULL;
  g_autoptr (GMappedFile) file_map = NULL;
  g_autoptr (GBytes) json_data = NULL;
  g_autoptr (GError) error = NULL;

  g_assert (self);
  g_assert (G_IS_FILE (json_file));

  /* Some filter source JSON files can be big (tens of megabytes), so instead
   * of reading the data for compilation, just map the source file in memory.
   */
  json_file_path = g_file_get_path (json_file);
  file_map = g_mapped_file_new (json_file_path,
                                FALSE,  /* writable */
                                &error);

  /* Immediately unlink a fetched file after it has been mapped. */
  if (!self->local) {
    LOG ("Unlinking fetched JSON file: %s", json_file_path);
    g_file_delete_async (json_file,
                         G_PRIORITY_LOW,
                         self->manager->cancellable,
                         (GAsyncReadyCallback)file_removed_cb,
                         NULL);
  }

  if (!file_map) {
    g_warning ("Cannot map filter %s source file %s: %s",
               filter_info_get_identifier (self),
               json_file_path, error->message);
    filter_info_setup_done (self);
    return;
  }

  json_data = g_mapped_file_get_bytes (file_map);
  checksum = g_compute_checksum_for_bytes (G_CHECKSUM_SHA256, json_data);

  if (self->found && self->checksum &&
      strcmp (self->checksum, checksum) == 0) {
    /* Even if the source did not change, the sidecar needs to be updated. */
    self->last_update = self->manager->update_time;
    filter_info_save_sidecar (self,
                              self->manager->cancellable,
                              (GAsyncReadyCallback)sidecar_saved_cb,
                              self);
    LOG ("Filter %s not stale, source checksum unchanged (%s), recompilation skipped.",
         filter_info_get_identifier (self), self->checksum);
    filter_info_setup_done (self);
  } else {
    FilterCompileData *data = g_new0 (FilterCompileData, 1);

    data->self = self;
    data->checksum = g_steal_pointer (&checksum);
    data->last_update = self->manager->update_time;
    data->update_last_update = TRUE;

    webkit_user_content_filter_store_save (self->manager->store,
                                           filter_info_get_identifier (self),
                                           json_data,
                                           self->manager->cancellable,
                                           (GAsyncReadyCallback)filter_saved_cb,
                                           data);
  }
}

static void
json_file_deleted (GObject      *source,
                   GAsyncResult *res,
                   gpointer      user_data)
{
  g_autoptr (GError) error = NULL;
  if (!g_file_delete_finish (G_FILE (source), res, &error))
    g_warning ("Could not delete filter json file %s: %s", g_file_peek_path (G_FILE (source)), error->message);
}

typedef struct {
  EphyDownload *download;
  FilterInfo *self;
} FilterJsonInfoAsyncData;

static void
filter_json_info_async_data_free (FilterJsonInfoAsyncData *data)
{
  g_object_unref (data->download);
  g_free (data);
}

static void
cancel_filter_downloads (EphyFiltersManager *manager)
{
  GList *downloads = g_steal_pointer (&manager->downloads);

  for (GList *l = downloads; l; l = l->next) {
    FilterJsonInfoAsyncData *data = l->data;

    g_signal_handlers_disconnect_by_data (data->download, data);
    ephy_download_cancel (data->download);
    filter_json_info_async_data_free (data);
  }

  g_list_free (downloads);
}

static void
json_file_info_callback (GObject      *source_object,
                         GAsyncResult *res,
                         gpointer      user_data)
{
  g_autoptr (GError) error = NULL;
  FilterJsonInfoAsyncData *data = user_data;
  GFile *json_file = G_FILE (source_object);
  g_autoptr (GFileInfo) info = g_file_query_info_finish (json_file, res, &error);
  const char *content_type = NULL;
  gboolean success = FALSE;

  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    goto out;

  if (info)
    content_type = g_file_info_get_content_type (info);
  else
    g_warning ("Couldn't query filter file %s: %s", ephy_download_get_destination (data->download), error->message);

  if (content_type && g_strcmp0 ("application/json", content_type) == 0) {
    filter_info_setup_load_file (data->self, json_file);
    success = TRUE;
  } else {
    g_warning ("Filter source %s has invalid MIME type: %s",
               ephy_download_get_destination (data->download),
               content_type);

    filter_info_setup_done (data->self);
  }

out:
  if (!success)
    g_file_delete_async (json_file, G_PRIORITY_DEFAULT, NULL, json_file_deleted, NULL);

  filter_json_info_async_data_free (data);
}

static void
download_completed_cb (EphyDownload            *download,
                       FilterJsonInfoAsyncData *data)
{
  g_autoptr (GFile) json_file = NULL;
  FilterInfo *self = data->self;

  g_assert (download);
  g_assert (data);
  g_assert (download == data->download);
  g_assert (self);

  g_signal_handlers_disconnect_by_data (download, data);
  self->manager->downloads = g_list_remove (self->manager->downloads, data);

  LOG ("Filter source %s fetched from <%s>", filter_info_get_identifier (self), self->source_uri);

  json_file = g_file_new_for_path (ephy_download_get_destination (download));
  g_file_query_info_async (json_file,
                           G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE,
                           G_FILE_QUERY_INFO_NONE,
                           G_PRIORITY_DEFAULT,
                           self->manager->cancellable,
                           json_file_info_callback,
                           data);
}

static void
download_errored_cb (EphyDownload            *download,
                     GError                  *error,
                     FilterJsonInfoAsyncData *data)
{
  FilterInfo *self = data->self;

  g_assert (download);
  g_assert (error);
  g_assert (data);
  g_assert (download == data->download);
  g_assert (self);

  g_signal_handlers_disconnect_by_data (download, data);
  self->manager->downloads = g_list_remove (self->manager->downloads, data);

  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
    filter_json_info_async_data_free (data);
    return;
  }

  if (g_error_matches (error, WEBKIT_DOWNLOAD_ERROR, WEBKIT_DOWNLOAD_ERROR_CANCELLED_BY_USER)) {
    g_warning ("Failed to download filter %s from <%s>: timeout was reached",
               filter_info_get_identifier (self), self->source_uri);
  } else {
    g_warning ("Failed to download filter %s from <%s>: %s",
               filter_info_get_identifier (self), self->source_uri,
               error ? error->message : "Unknown error");
  }

  /* There is not much else we can do if the download failed. Note that it
   * is still possible that if a precompiled version of the filter was found
   * that may get used instead.
   */
  filter_info_setup_done (self);

  filter_json_info_async_data_free (data);
}

static void
filter_info_setup_from_resource (FilterInfo *self)
{
  g_autoptr (GUri) uri = NULL;
  g_autoptr (GError) error = NULL;
  g_autoptr (GBytes) data = NULL;
  g_autofree char *checksum = NULL;
  const char *path;

  g_assert (self->is_resource);

  uri = g_uri_parse (self->source_uri, G_URI_FLAGS_NONE, &error);
  if (!uri) {
    g_warning ("Cannot parse filter resource URI <%s>: %s",
               self->source_uri, error->message);
    filter_info_setup_done (self);
    return;
  }

  path = g_uri_get_path (uri);
  if (!path) {
    g_warning ("Filter resource URI <%s> has no path.", self->source_uri);
    filter_info_setup_done (self);
    return;
  }

  data = g_resources_lookup_data (path, G_RESOURCE_LOOKUP_FLAGS_NONE, &error);
  if (!data) {
    g_warning ("Cannot load filter %s from resource <%s>: %s",
               filter_info_get_identifier (self), self->source_uri, error->message);
    filter_info_setup_done (self);
    return;
  }

  checksum = g_compute_checksum_for_bytes (G_CHECKSUM_SHA256, data);

  if (self->found && self->checksum && strcmp (self->checksum, checksum) == 0) {
    LOG ("Filter %s not stale, source checksum unchanged (%s), recompilation skipped.",
         filter_info_get_identifier (self), self->checksum);
    filter_info_setup_done (self);
    return;
  }

  g_free (self->checksum);
  self->checksum = g_steal_pointer (&checksum);
  self->last_update = self->manager->update_time;

  {
    FilterCompileData *compile_data = g_new0 (FilterCompileData, 1);

    compile_data->self = self;
    compile_data->checksum = g_steal_pointer (&checksum);

    webkit_user_content_filter_store_save (self->manager->store,
                                           filter_info_get_identifier (self),
                                           data,
                                           self->manager->cancellable,
                                           (GAsyncReadyCallback)filter_saved_cb,
                                           compile_data);
  }
}

static void
filter_load_cb (WebKitUserContentFilterStore *store,
                GAsyncResult                 *result,
                FilterInfo                   *self)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GFile) source_file = NULL;
  g_autoptr (GFile) json_file = NULL;
  g_autoptr (WebKitUserContentFilter) filter = NULL;
  EphyDownload *download;
  FilterJsonInfoAsyncData *data;

  g_assert (WEBKIT_IS_USER_CONTENT_FILTER_STORE (store));
  g_assert (result);
  g_assert (self);

  filter = webkit_user_content_filter_store_load_finish (store, result, &error);
  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;

  self->found = !!filter;

  if (filter) {
    LOG ("Found compiled filter %s.", filter_info_get_identifier (self));
    if (!self->is_resource)
      LOG ("Update %sneeded for filter %s (last update %" G_GINT64_FORMAT ", interval %us)",
           filter_info_needs_updating_from_source (self) ? "" : "not ",
           filter_info_get_identifier (self),
           self->last_update,
           self->manager->metered ? ADBLOCK_FILTER_UPDATE_FREQUENCY_METERED : ADBLOCK_FILTER_UPDATE_FREQUENCY);
    set_filter (self->manager, self, g_steal_pointer (&filter));
  } else if (g_error_matches (error,
                              WEBKIT_USER_CONTENT_FILTER_ERROR,
                              WEBKIT_USER_CONTENT_FILTER_ERROR_NOT_FOUND)) {
    LOG ("Compiled filter %s not found, needs fetching.",
         filter_info_get_identifier (self));
  } else {
    g_warning ("Lookup failed for compiled filter %s: %s.",
               filter_info_get_identifier (self),
               error->message);
  }

  if (self->is_resource) {
    filter_info_setup_from_resource (self);
    return;
  }

  if (self->found && !filter_info_needs_updating_from_source (self)) {
    filter_info_setup_done (self);
    return;
  }

  /* Even if a compiled filter was found, we may need to compile an updated
   * version if the local file has changed, or the contents of remote URIs
   * have changed. If an updated ruleset is available, it will replace the
   * precompiled version found above (if any) once it has been compiled.
   */
  LOG ("Loading filter %s from <%s>", filter_info_get_identifier (self), self->source_uri);

  /* Skip fetching local file:// URIs; load them directly. */
  source_file = g_file_new_for_uri (self->source_uri);
  if (self->local) {
    filter_info_setup_load_file (self, source_file);
    return;
  }

  if (self->found)
    filter_info_setup_done (self);

  /* Download non-local URIs. */
  download = ephy_download_new_for_uri_internal (self->source_uri);

  json_file = filter_info_get_source_file (self);
  ephy_download_set_destination (download, g_file_peek_path (json_file));
  ephy_download_disable_desktop_notification (download);
  ephy_download_set_timeout (download, 15 /* seconds */);
  webkit_download_set_allow_overwrite (ephy_download_get_webkit_download (download), TRUE);

  data = g_new0 (FilterJsonInfoAsyncData, 1);
  data->download = download;
  data->self = self;
  self->manager->downloads = g_list_prepend (self->manager->downloads, data);

  g_signal_connect (download, "completed",
                    G_CALLBACK (download_completed_cb), data);
  g_signal_connect (download, "error",
                    G_CALLBACK (download_errored_cb), data);
}

static void
filter_info_setup_start (FilterInfo *self)
{
  g_assert (self);

  if (!self->manager)
    return;

  LOG ("Setup started for <%s> id=%s", self->source_uri, filter_info_get_identifier (self));

  self->done = FALSE;
  webkit_user_content_filter_store_load (self->manager->store,
                                         filter_info_get_identifier (self),
                                         self->manager->cancellable,
                                         (GAsyncReadyCallback)filter_load_cb,
                                         self);
}

static void
filters_manager_ensure_initialized (EphyFiltersManager *manager)
{
  g_assert (EPHY_IS_FILTERS_MANAGER (manager));
  if (manager->is_initialized)
    return;

  LOG ("Setting EphyFiltersManager as initialized.");
  manager->is_initialized = TRUE;
  g_object_notify_by_pspec (G_OBJECT (manager),
                            object_properties[PROP_IS_INITIALIZED]);
}

static void
accumulate_filter_done (const char *identifier,
                        FilterInfo *filter,
                        gboolean   *done)
{
  g_assert (strcmp (identifier, filter_info_get_identifier (filter)) == 0);
  g_assert (g_hash_table_contains (filter->manager->filter_infos, identifier));

  *done = *done && filter->done;
}

static void
filter_info_setup_done (FilterInfo *self)
{
  gboolean done = self->done = TRUE;

  g_hash_table_foreach (self->manager->filter_infos,
                        (GHFunc)accumulate_filter_done,
                        &done);

  LOG ("Setup for filter %s from <%s> completed.",
       filter_info_get_identifier (self), self->source_uri);

  if (done) {
    LOG ("Setup completed for %u filters.",
         g_hash_table_size (self->manager->filter_infos));
    filters_manager_ensure_initialized (self->manager);
  }
}

static void
filter_removed_cb (WebKitUserContentFilterStore *store,
                   GAsyncResult                 *result,
                   void                         *user_data)
{
  g_autoptr (GError) error = NULL;

  g_assert (WEBKIT_IS_USER_CONTENT_FILTER_STORE (store));
  g_assert (result);

  if (!webkit_user_content_filter_store_remove_finish (store,
                                                       result,
                                                       &error) &&
      !g_error_matches (error,
                        WEBKIT_USER_CONTENT_FILTER_ERROR,
                        WEBKIT_USER_CONTENT_FILTER_ERROR_NOT_FOUND) &&
      !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
    g_warning ("Cannot remove compiled filter: %s", error->message);
  }
}

static void
remove_unused_filter (const char         *identifier,
                      FilterInfo         *filter,
                      EphyFiltersManager *manager)
{
  g_autoptr (GFile) sidecar_file = filter_info_get_sidecar_file (filter);

  g_assert (strcmp (identifier, filter_info_get_identifier (filter)) == 0);
  g_assert (!g_hash_table_contains (filter->manager->filter_infos, identifier));

  g_file_delete_async (sidecar_file,
                       G_PRIORITY_LOW,
                       filter->manager->cancellable,
                       (GAsyncReadyCallback)file_removed_cb,
                       NULL);
  webkit_user_content_filter_store_remove (filter->manager->store,
                                           identifier,
                                           filter->manager->cancellable,
                                           (GAsyncReadyCallback)filter_removed_cb,
                                           NULL);
  LOG ("Filter %s removal scheduled scheduled.", identifier);
}

void
sidecar_loaded_cb (GObject      *source_object,
                   GAsyncResult *result,
                   FilterInfo   *self)
{
  g_autoptr (GError) error = NULL;
  if (!filter_info_load_sidecar_finish (result, &error)) {
    if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
      return;

    if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND)) {
      LOG ("Sidecar missing for filter %s: %s",
           filter_info_get_identifier (self),
           error->message);
    } else {
      g_warning ("Cannot load sidecar file for filter %s: %s",
                 filter_info_get_identifier (self),
                 error->message);
    }
  }
  filter_info_setup_start (self);
}

/* URLs are provided by https://gitlab.com/eyeo/filterlists/contentblockerlists/-/tree/master
 *
 * Note these filters are hardly ideal, because they add all of EasyList again,
 * whereas what we actually want is only the locale-specific filters. Oh well.
 */
struct adblocker_map {
  const char *lang;
  const char *url;
} adblockers[] = {
  { "cn", "https://easylist-downloads.adblockplus.org/easylist+easylistchina-minified.json"},
  { "de", "https://easylist-downloads.adblockplus.org/easylist+easylistgermany-minified.json" },
  { "es", "https://easylist-downloads.adblockplus.org/easylist+easylistspanish-minified.json"},
  { "fr", "https://easylist-downloads.adblockplus.org/easylist+liste_fr-minified.json"},
  { "it", "https://easylist-downloads.adblockplus.org/easylist+easylistitaly-minified.json"},
  { "nl", "https://easylist-downloads.adblockplus.org/easylist+easylistdutch-minified.json"},
  { NULL, NULL }
};

static char **
remove_invalid_and_duplicate_filters (char **filters)
{
  g_autoptr (GStrvBuilder) builder = g_strv_builder_new ();
  g_autoptr (GHashTable) seen = g_hash_table_new (g_str_hash, g_str_equal);

  for (guint i = 0; filters[i]; i++) {
    g_autofree char *scheme = g_uri_parse_scheme (filters[i]);

    if (!scheme) {
      g_warning ("Ignoring invalid filter URI: %s", filters[i]);
      continue;
    }

    if (g_hash_table_contains (seen, filters[i]))
      continue;

    g_hash_table_add (seen, filters[i]);
    g_strv_builder_add (builder, filters[i]);
  }

  return g_strv_builder_end (builder);
}

static char **
compute_localized_filters (EphyFiltersManager *manager)
{
  g_auto (GStrv) filters = NULL;
  g_auto (GStrv) languages = NULL;
  g_autofree const char **default_filters = NULL; /* shallow autofree: the contained strings are unowned */
  g_autoptr (GVariant) default_value = NULL;
  g_autoptr (GStrvBuilder) builder = NULL;
  int n_languages;

  /* If the user has touched the value of the setting, respect it exactly.
   * (Except the value must not contain duplicates.)
   */
  if (g_settings_get_user_value (EPHY_SETTINGS_MAIN, EPHY_PREFS_CONTENT_FILTERS)) {
    filters = g_settings_get_strv (EPHY_SETTINGS_MAIN, EPHY_PREFS_CONTENT_FILTERS);
    return remove_invalid_and_duplicate_filters (filters);
  }

  default_value = g_settings_get_default_value (EPHY_SETTINGS_MAIN, EPHY_PREFS_CONTENT_FILTERS);
  default_filters = g_variant_get_strv (default_value, NULL);

  builder = g_strv_builder_new ();
  g_strv_builder_addv (builder, default_filters);

  languages = ephy_langs_get_languages ();
  n_languages = g_strv_length (languages);

  for (int lang = 0; lang < n_languages; lang++) {
    languages[lang] = g_strdelimit (languages[lang], "_", '\0');
    languages[lang] = g_strdelimit (languages[lang], "-", '\0');
  }

  for (int lang = 0; lang < n_languages; lang++) {
    for (int idx = 0; adblockers[idx].lang; idx++) {
      if (g_ascii_strcasecmp (languages[lang], adblockers[idx].lang) == 0)
        g_strv_builder_add (builder, adblockers[idx].url);
    }
  }

  /* Need to guard against duplicates because they will be common. E.g. the
   * original languages list may contain "it-IT" and "it". But then the code
   * above sanitizes it to just "it" and "it".
   */
  filters = g_strv_builder_end (builder);
  return remove_invalid_and_duplicate_filters (filters);
}

static void
clear_filters_list (EphyFiltersManager *manager)
{
  if (!manager->filters)
    return;

  for (size_t i = 0; i < manager->num_filters; i++) {
    if (manager->filters[i])
      webkit_user_content_filter_unref (manager->filters[i]);
  }

  g_clear_pointer (&manager->filters, g_free);
  manager->num_filters = 0;
  manager->generation++;
}

static void
update_filter (EphyFiltersManager *manager,
               GHashTable         *old_filters,
               FilterDefinition   *definition,
               guint               index)
{
  g_autofree char *filter_id = filter_info_identifier_for_source_uri (definition->source_uri);
  FilterInfo *filter_info = NULL;
  char *old_filter_id = NULL;
  gboolean is_new;

  /* Check whether there was already a FilterInfo for the URI in the old
   * filters table, and reuse it instead of creating a new one and reloading
   * the sidecar file from disk.
   *
   * Note that the value is stolen from the old hash table in order to
   * look it up and remove it from the old table *without* destroying it.
   */
  if (g_hash_table_steal_extended (old_filters,
                                   filter_id,
                                   (void **)&old_filter_id,
                                   (void **)&filter_info)) {
    g_assert (strcmp (old_filter_id, filter_id) == 0);
    g_assert (strcmp (old_filter_id, filter_info_get_identifier (filter_info)) == 0);

    LOG ("Filter %s in old set, stolen and starting setup.", filter_id);
    filter_info->index = index;
    filter_info_update_definition (filter_info, definition);
    filter_info_setup_start (filter_info);
  } else {
    /* Filter was not present in the old hash table: create a FilterInfo
     * for the URI and start by loading its sidecar file.
     */
    LOG ("Filter %s not in old set, creating anew.", filter_id);
    filter_info = filter_info_new (definition, manager);
    filter_info->identifier = g_steal_pointer (&filter_id);
    filter_info->index = index;
    filter_info_load_sidecar (filter_info,
                              manager->cancellable,
                              (GAsyncReadyCallback)sidecar_loaded_cb,
                              filter_info);
  }

  is_new = g_hash_table_replace (manager->filter_infos,
                                 (void *)filter_info_get_identifier (filter_info),
                                 filter_info);

  /* This assertion is important because the hash table owns the FilterInfo,
   * but we just started an async operation on the FilterInfo above. If a
   * FilterInfo gets removed from the table, it will be destroyed, resulting
   * in use after free. So we must ensure there are no duplicates.
   */
  g_assert (is_new);
}

static void
update_adblock_filter_files_cb (GSettings          *settings,
                                char               *key,
                                EphyFiltersManager *manager)
{
  const gint64 update_time = g_get_real_time () / G_USEC_PER_SEC;
  g_autoptr (GHashTable) old_filters = NULL;
  g_autoptr (GPtrArray) definitions = NULL;
  g_auto (GStrv) uris = NULL;
  gboolean adblock_enabled = g_settings_get_boolean (EPHY_SETTINGS_WEB, EPHY_PREFS_WEB_ENABLE_ADBLOCK);
  gboolean hush_enabled = !g_settings_get_boolean (EPHY_SETTINGS_WEB, EPHY_PREFS_WEB_ENABLE_COOKIE_BANNER);

  g_assert (manager);

  manager->update_time = update_time;

  /* We need to always start with a clear state because the user might have
   * disabled adblocking or removed filters.
   */
  clear_filters_list (manager);

  cancel_filter_downloads (manager);

  old_filters = g_steal_pointer (&manager->filter_infos);
  manager->filter_infos = create_filter_infos_table ();

  /* Only once at a time please! Newest set of filters wins.
   *
   * Warning: the FilterInfo objects are owned by the hash table. Cancelling
   * manager->cancellable is what prevents use after free during GTask async
   * operations; filter downloads are canceled separately by
   * cancel_filter_downloads() above. The code in this file follows the usual
   * rule: async operations must check for cancellation *before* looking at
   * the filter infos, because they may be dangling pointers if canceled.
   */
  g_cancellable_cancel (manager->cancellable);
  g_object_unref (manager->cancellable);
  manager->cancellable = g_cancellable_new ();

  if (!adblock_enabled && !hush_enabled) {
    LOG ("Filters are disabled, skipping update.");
    /* If the ad blocker is disabled, initialization is done. */
    filters_manager_ensure_initialized (manager);
    return;
  }

  definitions = g_ptr_array_new_with_free_func ((GDestroyNotify)filter_definition_free);

  if (adblock_enabled) {
    uris = compute_localized_filters (manager);
    for (guint i = 0; uris[i]; i++) {
      FilterDefinition *definition = g_new0 (FilterDefinition, 1);
      definition->source_uri = g_strdup (uris[i]);
      g_ptr_array_add (definitions, definition);
    }
  }

  if (hush_enabled) {
    FilterDefinition *definition = g_new0 (FilterDefinition, 1);
    definition->source_uri = g_strdup (HUSH_RESOURCE_URI);
    definition->apply_when_ads_allowed = TRUE;
    g_ptr_array_add (definitions, definition);
  }

  manager->num_filters = definitions->len;
  manager->filters = g_new0 (WebKitUserContentFilter *, manager->num_filters);

  for (guint i = 0; i < definitions->len; i++)
    update_filter (manager, old_filters, g_ptr_array_index (definitions, i), i);

  /* Remove the filters which are no longer in the configured set. */
  g_hash_table_foreach (old_filters,
                        (GHFunc)remove_unused_filter,
                        manager);

  /* If there is no filter work to wait for, initialization is already done. */
  if (g_hash_table_size (manager->filter_infos) == 0)
    filters_manager_ensure_initialized (manager);
}

static void
ephy_filters_manager_dispose (GObject *object)
{
  EphyFiltersManager *manager = EPHY_FILTERS_MANAGER (object);

  g_clear_handle_id (&manager->update_timeout_id, g_source_remove);

  cancel_filter_downloads (manager);

  if (manager->cancellable) {
    g_cancellable_cancel (manager->cancellable);
    g_clear_object (&manager->cancellable);
  }
  g_clear_object (&manager->store);

  G_OBJECT_CLASS (ephy_filters_manager_parent_class)->dispose (object);
}

static void
ephy_filters_manager_finalize (GObject *object)
{
  EphyFiltersManager *manager = EPHY_FILTERS_MANAGER (object);

  clear_filters_list (manager);

  g_clear_pointer (&manager->filter_infos, g_hash_table_unref);
  g_free (manager->filters_dir);

  G_OBJECT_CLASS (ephy_filters_manager_parent_class)->finalize (object);
}

static gboolean
update_timeout_cb (EphyFiltersManager *manager)
{
  g_assert (EPHY_IS_FILTERS_MANAGER (manager));
  update_adblock_filter_files_cb (NULL, NULL, manager);
  return G_SOURCE_CONTINUE;
}

static void
schedule_update_timeout (EphyFiltersManager *manager)
{
  g_clear_handle_id (&manager->update_timeout_id, g_source_remove);
  manager->update_timeout_id =
    g_timeout_add_seconds (manager->metered
                             ? ADBLOCK_FILTER_UPDATE_FREQUENCY_METERED
                             : ADBLOCK_FILTER_UPDATE_FREQUENCY,
                           (GSourceFunc)update_timeout_cb,
                           manager);
}

static void
on_network_metered (GNetworkMonitor    *monitor,
                    GParamSpec         *pspec,
                    EphyFiltersManager *manager)
{
  gboolean metered = g_network_monitor_get_network_metered (monitor);
  gboolean was_metered = manager->metered;

  if (was_metered == metered)
    return;

  manager->metered = metered;

  if (was_metered && !metered)
    update_adblock_filter_files_cb (NULL, NULL, manager);

  schedule_update_timeout (manager);
}

static void
ephy_filters_manager_constructed (GObject *object)
{
  EphyFiltersManager *manager = EPHY_FILTERS_MANAGER (object);
  EphyEmbedShell *shell = ephy_embed_shell_get_default ();
  EphyEmbedShellMode mode = ephy_embed_shell_get_mode (shell);
  g_autofree char *saved_filters_dir = NULL;

  G_OBJECT_CLASS (ephy_filters_manager_parent_class)->constructed (object);

  if (mode == EPHY_EMBED_SHELL_MODE_TEST || mode == EPHY_EMBED_SHELL_MODE_AUTOMATION)
    return;

  if (!manager->filters_dir) {
    g_autofree char *cache_dir = ephy_default_cache_dir ();
    manager->filters_dir = g_build_filename (cache_dir, "adblock", NULL);
  }

  saved_filters_dir = g_build_filename (manager->filters_dir, "compiled", NULL);
  g_mkdir_with_parents (saved_filters_dir, 0700);
  manager->store = webkit_user_content_filter_store_new (saved_filters_dir);

  /* Note: up here because we must connect *before* reading the settings. */
  g_signal_connect_object (EPHY_SETTINGS_MAIN, "changed::" EPHY_PREFS_CONTENT_FILTERS,
                           G_CALLBACK (update_adblock_filter_files_cb), manager, G_CONNECT_DEFAULT);
  g_signal_connect_object (EPHY_SETTINGS_WEB, "changed::" EPHY_PREFS_WEB_ENABLE_ADBLOCK,
                           G_CALLBACK (update_adblock_filter_files_cb), manager, G_CONNECT_DEFAULT);
  g_signal_connect_object (EPHY_SETTINGS_WEB, "changed::" EPHY_PREFS_WEB_ENABLE_COOKIE_BANNER,
                           G_CALLBACK (update_adblock_filter_files_cb), manager, G_CONNECT_DEFAULT);

  manager->metered = g_network_monitor_get_network_metered (g_network_monitor_get_default ());

  g_signal_connect_object (g_network_monitor_get_default (), "notify::network-metered", G_CALLBACK (on_network_metered), manager, G_CONNECT_DEFAULT);

  update_adblock_filter_files_cb (NULL, NULL, manager);

  schedule_update_timeout (manager);
}

static void
ephy_filters_manager_set_property (GObject      *object,
                                   guint         prop_id,
                                   const GValue *value,
                                   GParamSpec   *pspec)
{
  EphyFiltersManager *manager = EPHY_FILTERS_MANAGER (object);

  switch ((EphyFiltersManagerProps)prop_id) {
    case PROP_FILTERS_DIR:
      manager->filters_dir = g_value_dup_string (value);
      break;
    case PROP_IS_INITIALIZED:
      manager->is_initialized = g_value_get_boolean (value);
      break;
  }
}

static void
ephy_filters_manager_get_property (GObject    *object,
                                   guint       prop_id,
                                   GValue     *value,
                                   GParamSpec *pspec)
{
  EphyFiltersManager *manager = EPHY_FILTERS_MANAGER (object);

  switch ((EphyFiltersManagerProps)prop_id) {
    case PROP_FILTERS_DIR:
      g_value_set_string (value, manager->filters_dir);
      break;
    case PROP_IS_INITIALIZED:
      g_value_set_boolean (value, manager->is_initialized);
      break;
  }
}

static void
ephy_filters_manager_class_init (EphyFiltersManagerClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);

  object_class->constructed = ephy_filters_manager_constructed;
  object_class->dispose = ephy_filters_manager_dispose;
  object_class->finalize = ephy_filters_manager_finalize;
  object_class->set_property = ephy_filters_manager_set_property;
  object_class->get_property = ephy_filters_manager_get_property;

  object_properties[PROP_FILTERS_DIR] =
    g_param_spec_string ("filters-dir",
                         NULL, NULL,
                         NULL,
                         G_PARAM_READWRITE | G_PARAM_CONSTRUCT_ONLY | G_PARAM_STATIC_STRINGS);

  object_properties[PROP_IS_INITIALIZED] =
    g_param_spec_boolean ("is-initialized",
                          NULL, NULL,
                          FALSE,
                          G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);

  g_object_class_install_properties (object_class,
                                     G_N_ELEMENTS (object_properties),
                                     object_properties);
}

static void
ephy_filters_manager_init (EphyFiltersManager *manager)
{
  manager->cancellable = g_cancellable_new ();
  manager->filter_infos = create_filter_infos_table ();
}

EphyFiltersManager *
ephy_filters_manager_new (const char *filters_dir)
{
  return EPHY_FILTERS_MANAGER (g_object_new (EPHY_TYPE_FILTERS_MANAGER,
                                             "filters-dir", filters_dir,
                                             NULL));
}

gboolean
ephy_filters_manager_get_is_initialized (EphyFiltersManager *manager)
{
  return manager->is_initialized;
}

static void
add_compiled_filter_to_ucm (EphyFiltersManager       *manager,
                            WebKitUserContentManager *ucm,
                            size_t                    index)
{
  if (manager->filters[index]) {
    LOG ("Added filters object at position %" G_GSIZE_FORMAT " to user content manager %p", index, ucm);
    webkit_user_content_manager_add_filter (ucm, manager->filters[index]);
  } else {
    LOG ("Filters object at position %" G_GSIZE_FORMAT " is missing from the filters list. This is normal only if you just started Epiphany or modified your filters setting, or if the download timed out.", index);
  }
}

void
ephy_filters_manager_refresh_ucm_filters (EphyFiltersManager       *manager,
                                          WebKitUserContentManager *ucm,
                                          gboolean                  forbids_ads)
{
  typedef struct {
    gboolean forbids_ads;
    guint64 generation;
  } AdblockState;

  AdblockState *current_state = g_object_get_data (G_OBJECT (ucm), "ephy-adblock-state");
  if (current_state && current_state->forbids_ads == forbids_ads && current_state->generation == manager->generation)
    return;

  LOG ("Refreshing user content manager %p because state has changed", ucm);

  if (!current_state) {
    current_state = g_new (AdblockState, 1);
    g_object_set_data_full (G_OBJECT (ucm), "ephy-adblock-state", current_state, g_free);
  }

  current_state->forbids_ads = forbids_ads;
  current_state->generation = manager->generation;

  webkit_user_content_manager_remove_all_filters (ucm);

  if (!forbids_ads) {
    GHashTableIter iter;
    gpointer value;

    g_hash_table_iter_init (&iter, manager->filter_infos);
    while (g_hash_table_iter_next (&iter, NULL, &value)) {
      FilterInfo *filter_info = value;

      if (filter_info->apply_when_ads_allowed)
        add_compiled_filter_to_ucm (manager, ucm, filter_info->index);
    }
    return;
  }

  /* It's possible for not all filters to be initialized if (a) a download timed
   * out, or (b) if the user has just modified the setting and not all filters
   * have been loaded yet. If so, no choice but to skip it.
   */
  for (size_t i = 0; i < manager->num_filters; i++)
    add_compiled_filter_to_ucm (manager, ucm, i);
}
