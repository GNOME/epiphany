/* -*- Mode: C; tab-width: 2; indent-tabs-mode: nil; c-basic-offset: 2 -*- */
/*
 *  Copyright © 2025 Jan-Michael Brummer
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

#include "ephy-passwords-view.h"

#include "ephy-embed-container.h"
#include "ephy-shell.h"
#include "ephy-uri-helpers.h"

#include "preferences/ephy-data-view.h"

struct _EphyPasswordsView {
  AdwDialog parent_instance;

  GtkWidget *remember_switch;

  EphyPasswordManager *manager;
  EphyDataView *data_view;
  GList *records;
  GtkWidget *toast_overlay;
  GtkWidget *current_section;
  GtkWidget *current_listbox;
  GtkWidget *other_section;
  GtkWidget *other_heading;
  GtkWidget *listbox;
  GtkWidget *confirmation_dialog;

  char *current_origin;
  GCancellable *cancellable;

  guint refresh_source_id;
  char *expanded_record_id;
};

G_DEFINE_FINAL_TYPE (EphyPasswordsView, ephy_passwords_view, ADW_TYPE_DIALOG)

static void populate_model (EphyPasswordsView *passwords_view);
static GtkWidget *confirmation_dialog_construct (EphyPasswordsView *self);
static void schedule_passwords_refresh (EphyPasswordsView *self);
static void ephy_passwords_view_dispose (GObject *object);

static void
on_search_text_changed (EphyPasswordsView *passwords_view)
{
  ephy_data_view_set_has_search_results (EPHY_DATA_VIEW (passwords_view->data_view), FALSE);
  gtk_list_box_invalidate_filter (GTK_LIST_BOX (passwords_view->current_listbox));
  gtk_list_box_invalidate_filter (GTK_LIST_BOX (passwords_view->listbox));
}

static gboolean
on_clear_button_clicked (EphyPasswordsView *self)
{
  if (!ephy_data_view_get_has_data (EPHY_DATA_VIEW (self->data_view)))
    return GDK_EVENT_PROPAGATE;

  if (!self->confirmation_dialog) {
    GtkWidget **confirmation_dialog;

    self->confirmation_dialog = confirmation_dialog_construct (self);
    confirmation_dialog = &self->confirmation_dialog;
    g_object_add_weak_pointer (G_OBJECT (self->confirmation_dialog),
                               (gpointer *)confirmation_dialog);
  }

  adw_dialog_present (ADW_DIALOG (self->confirmation_dialog), GTK_WIDGET (gtk_widget_get_root (GTK_WIDGET (self))));

  return GDK_EVENT_STOP;
}

static void
forget_operation_finished_cb (GObject      *source_object,
                              GAsyncResult *result,
                              gpointer      user_data)
{
  EphyPasswordsView *passwords_view = user_data;
  g_autoptr (GError) error = NULL;

  if (!ephy_password_manager_forget_finish (EPHY_PASSWORD_MANAGER (source_object), result, &error)) {
    if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
      g_warning ("Failed to forget password: %s", error->message);
      ephy_data_view_set_is_loading (EPHY_DATA_VIEW (passwords_view->data_view), FALSE);
    }
    return;
  }

  /* Repopulate the list */
  ephy_data_view_set_has_data (EPHY_DATA_VIEW (passwords_view->data_view), FALSE);
  populate_model (passwords_view);
}

static void
forget_clicked (GtkWidget *button,
                gpointer   user_data)
{
  EphyPasswordRecord *record = EPHY_PASSWORD_RECORD (user_data);
  EphyPasswordsView *passwords_view = g_object_get_data (G_OBJECT (record), "passwords-view");

  ephy_password_manager_forget (passwords_view->manager,
                                ephy_password_record_get_id (record),
                                passwords_view->cancellable,
                                forget_operation_finished_cb,
                                passwords_view);

  /* Clear internal state */
  gtk_list_box_remove_all (GTK_LIST_BOX (passwords_view->current_listbox));
  gtk_list_box_remove_all (GTK_LIST_BOX (passwords_view->listbox));
  gtk_widget_set_visible (passwords_view->current_section, FALSE);
  gtk_widget_set_visible (passwords_view->other_heading, FALSE);
  gtk_widget_set_visible (passwords_view->other_section, TRUE);
  g_clear_list (&passwords_view->records, g_object_unref);

  /* Present loading spinner while waiting for the async forget op to finish */
  ephy_data_view_set_is_loading (EPHY_DATA_VIEW (passwords_view->data_view), TRUE);
}


static void
copy_password_clicked (GtkWidget *button,
                       gpointer   user_data)
{
  EphyPasswordRecord *record = EPHY_PASSWORD_RECORD (user_data);
  const char *password = ephy_password_record_get_password (record);

  if (password) {
    EphyPasswordsView *self = EPHY_PASSWORDS_VIEW (gtk_widget_get_ancestor (button, EPHY_TYPE_PASSWORDS_VIEW));
    AdwToastOverlay *toast_overlay = ephy_data_view_get_toast_overlay (self->data_view);
    AdwToast *toast = adw_toast_new (_("Password copied"));

    gdk_clipboard_set_text (gtk_widget_get_clipboard (GTK_WIDGET (button)), password);
    adw_toast_overlay_add_toast (toast_overlay, toast);
  }
}

static void
copy_username_clicked (GtkWidget *button,
                       gpointer   user_data)
{
  EphyPasswordRecord *record = EPHY_PASSWORD_RECORD (user_data);
  const char *username = ephy_password_record_get_username (record);

  if (username)
    gdk_clipboard_set_text (gtk_widget_get_clipboard (GTK_WIDGET (button)), username);
}

static void
ephy_passwords_view_finalize (GObject *object)
{
  EphyPasswordsView *self = EPHY_PASSWORDS_VIEW (object);

  g_clear_pointer (&self->current_origin, g_free);

  G_OBJECT_CLASS (ephy_passwords_view_parent_class)->finalize (object);
}

static void
ephy_passwords_view_class_init (EphyPasswordsViewClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  object_class->dispose = ephy_passwords_view_dispose;
  object_class->finalize = ephy_passwords_view_finalize;

  gtk_widget_class_set_template_from_resource (widget_class,
                                               "/org/gnome/epiphany/gtk/passwords-view.ui");

  gtk_widget_class_bind_template_child (widget_class, EphyPasswordsView, current_section);
  gtk_widget_class_bind_template_child (widget_class, EphyPasswordsView, current_listbox);
  gtk_widget_class_bind_template_child (widget_class, EphyPasswordsView, other_section);
  gtk_widget_class_bind_template_child (widget_class, EphyPasswordsView, other_heading);
  gtk_widget_class_bind_template_child (widget_class, EphyPasswordsView, listbox);
  gtk_widget_class_bind_template_child (widget_class, EphyPasswordsView, data_view);

  gtk_widget_class_bind_template_callback (widget_class, on_search_text_changed);
  gtk_widget_class_bind_template_callback (widget_class, on_clear_button_clicked);

  gtk_widget_class_add_binding (widget_class, GDK_KEY_Delete, GDK_SHIFT_MASK,
                                (GtkShortcutFunc)on_clear_button_clicked,
                                NULL);
}

static void
ephy_passwords_view_dispose (GObject *object)
{
  EphyPasswordsView *self = EPHY_PASSWORDS_VIEW (object);

  g_cancellable_cancel (self->cancellable);
  g_clear_object (&self->cancellable);
  g_clear_handle_id (&self->refresh_source_id, g_source_remove);
  g_clear_pointer (&self->expanded_record_id, g_free);
  g_clear_list (&self->records, g_object_unref);

  G_OBJECT_CLASS (ephy_passwords_view_parent_class)->dispose (object);
}

static void
confirmation_dialog_response_cb (EphyPasswordsView *self)
{
  ephy_password_manager_forget_all (self->manager);

  gtk_list_box_remove_all (GTK_LIST_BOX (self->current_listbox));
  gtk_list_box_remove_all (GTK_LIST_BOX (self->listbox));
  gtk_widget_set_visible (self->current_section, FALSE);
  gtk_widget_set_visible (self->other_heading, FALSE);
  gtk_widget_set_visible (self->other_section, TRUE);
  ephy_data_view_set_has_data (EPHY_DATA_VIEW (self->data_view), FALSE);

  g_clear_list (&self->records, g_object_unref);
}

static GtkWidget *
confirmation_dialog_construct (EphyPasswordsView *self)
{
  AdwDialog *dialog;

  dialog = adw_alert_dialog_new (_("Delete All Passwords?"),
                                 _("This will clear all locally stored passwords, and can not be undone."));

  adw_alert_dialog_add_responses (ADW_ALERT_DIALOG (dialog),
                                  "cancel", _("_Cancel"),
                                  "delete", _("_Delete"),
                                  NULL);
  adw_alert_dialog_set_response_appearance (ADW_ALERT_DIALOG (dialog),
                                            "delete",
                                            ADW_RESPONSE_DESTRUCTIVE);

  g_signal_connect_swapped (dialog, "response::delete",
                            G_CALLBACK (confirmation_dialog_response_cb),
                            self);

  return GTK_WIDGET (dialog);
}

static void
on_username_apply (AdwEntryRow *row,
                   gpointer     user_data)
{
  EphyPasswordsView *self = EPHY_PASSWORDS_VIEW (user_data);
  GtkWidget *expander_row = gtk_widget_get_ancestor (GTK_WIDGET (row), ADW_TYPE_EXPANDER_ROW);
  EphyPasswordRecord *record = g_object_get_data (G_OBJECT (expander_row), "record");
  const char *new_username = gtk_editable_get_text (GTK_EDITABLE (row));

  ephy_password_manager_save (self->manager,
                              ephy_password_record_get_origin (record),
                              ephy_password_record_get_target_origin (record),
                              ephy_password_record_get_username (record),
                              new_username,
                              ephy_password_record_get_password (record),
                              ephy_password_record_get_username_field (record),
                              ephy_password_record_get_password_field (record),
                              FALSE);

  ephy_password_record_set_username (record, new_username);
  adw_expander_row_set_subtitle (ADW_EXPANDER_ROW (expander_row), new_username);
}

static void
on_password_apply (AdwEntryRow *row,
                   gpointer     user_data)
{
  EphyPasswordsView *self = EPHY_PASSWORDS_VIEW (user_data);
  GtkWidget *expander_row = gtk_widget_get_ancestor (GTK_WIDGET (row), ADW_TYPE_EXPANDER_ROW);
  EphyPasswordRecord *record = g_object_get_data (G_OBJECT (expander_row), "record");
  const char *new_password = gtk_editable_get_text (GTK_EDITABLE (row));

  ephy_password_manager_save (self->manager,
                              ephy_password_record_get_origin (record),
                              ephy_password_record_get_target_origin (record),
                              ephy_password_record_get_username (record),
                              ephy_password_record_get_username (record),
                              new_password,
                              ephy_password_record_get_username_field (record),
                              ephy_password_record_get_password_field (record),
                              FALSE);

  ephy_password_record_set_password (record, new_password);
}

static void
populate_model_cb (GObject      *source_object,
                   GAsyncResult *result,
                   gpointer      user_data)
{
  EphyPasswordsView *passwords_view = EPHY_PASSWORDS_VIEW (user_data);
  g_autoptr (GError) error = NULL;
  GList *records;
  gboolean has_current = FALSE;
  gboolean has_other = FALSE;

  records = ephy_password_manager_query_finish (EPHY_PASSWORD_MANAGER (source_object), result, &error);
  if (error) {
    if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
      g_warning ("Failed to query passwords: %s", error->message);
      ephy_data_view_set_is_loading (EPHY_DATA_VIEW (passwords_view->data_view), FALSE);
    }
    return;
  }

  ephy_data_view_set_is_loading (EPHY_DATA_VIEW (passwords_view->data_view), FALSE);

  gtk_list_box_remove_all (GTK_LIST_BOX (passwords_view->current_listbox));
  gtk_list_box_remove_all (GTK_LIST_BOX (passwords_view->listbox));
  g_clear_list (&passwords_view->records, g_object_unref);

  for (GList *l = records; l && l->data; l = l->next) {
    EphyPasswordRecord *record = EPHY_PASSWORD_RECORD (l->data);
    GtkWidget *row;
    GtkWidget *sub_row;
    GtkWidget *button;
    const char *text;
    const char *username;
    const char *origin;
    gboolean is_current;

    row = adw_expander_row_new ();
    g_object_set_data (G_OBJECT (row), "record", record);
    adw_preferences_row_set_use_markup (ADW_PREFERENCES_ROW (row), FALSE);
    origin = ephy_password_record_get_origin (record);
    adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row), origin);
    username = ephy_password_record_get_username (record);
    if (username)
      adw_expander_row_set_subtitle (ADW_EXPANDER_ROW (row), username);
    adw_expander_row_set_show_enable_switch (ADW_EXPANDER_ROW (row), FALSE);

    button = gtk_button_new_from_icon_name ("edit-copy-symbolic");
    gtk_widget_set_valign (button, GTK_ALIGN_CENTER);
    gtk_widget_set_tooltip_text (button, _("Copy password"));
    gtk_widget_add_css_class (button, "flat");
    adw_expander_row_add_suffix (ADW_EXPANDER_ROW (row), button);
    g_signal_connect (button, "clicked", G_CALLBACK (copy_password_clicked), record);

    /* Username */
    sub_row = adw_entry_row_new ();
    adw_preferences_row_set_title (ADW_PREFERENCES_ROW (sub_row), _("Username"));
    adw_entry_row_set_show_apply_button (ADW_ENTRY_ROW (sub_row), TRUE);
    g_signal_connect (sub_row, "apply", G_CALLBACK (on_username_apply), passwords_view);
    adw_expander_row_add_row (ADW_EXPANDER_ROW (row), sub_row);

    text = ephy_password_record_get_username (record);
    if (text)
      gtk_editable_set_text (GTK_EDITABLE (sub_row), text);

    button = gtk_button_new_from_icon_name ("edit-copy-symbolic");
    g_signal_connect (button, "clicked", G_CALLBACK (copy_username_clicked), record);
    gtk_widget_set_tooltip_text (button, _("Copy username"));
    gtk_widget_set_valign (button, GTK_ALIGN_CENTER);
    gtk_widget_add_css_class (button, "flat");
    adw_entry_row_add_suffix (ADW_ENTRY_ROW (sub_row), button);

    /* Password */
    sub_row = adw_password_entry_row_new ();
    adw_preferences_row_set_title (ADW_PREFERENCES_ROW (sub_row), _("Password"));
    adw_entry_row_set_show_apply_button (ADW_ENTRY_ROW (sub_row), TRUE);
    g_signal_connect (sub_row, "apply", G_CALLBACK (on_password_apply), passwords_view);
    adw_expander_row_add_row (ADW_EXPANDER_ROW (row), sub_row);

    text = ephy_password_record_get_password (record);
    if (text)
      gtk_editable_set_text (GTK_EDITABLE (sub_row), text);

    /* Remove button */
    sub_row = adw_action_row_new ();
    adw_expander_row_add_row (ADW_EXPANDER_ROW (row), sub_row);

    button = gtk_button_new_with_label (_("Remove Password"));
    gtk_widget_set_valign (button, GTK_ALIGN_CENTER);
    gtk_widget_add_css_class (button, "destructive-action");
    g_signal_connect (button, "clicked", G_CALLBACK (forget_clicked), record);
    adw_action_row_add_suffix (ADW_ACTION_ROW (sub_row), button);

    g_object_set_data (G_OBJECT (record), "passwords-view", passwords_view);

    is_current = passwords_view->current_origin && g_strcmp0 (origin, passwords_view->current_origin) == 0;
    if (is_current) {
      gtk_list_box_append (GTK_LIST_BOX (passwords_view->current_listbox), row);
      has_current = TRUE;
    } else {
      gtk_list_box_append (GTK_LIST_BOX (passwords_view->listbox), row);
      has_other = TRUE;
    }

    if (passwords_view->expanded_record_id &&
        g_strcmp0 (passwords_view->expanded_record_id, ephy_password_record_get_id (record)) == 0)
      adw_expander_row_set_expanded (ADW_EXPANDER_ROW (row), TRUE);
  }

  g_clear_pointer (&passwords_view->expanded_record_id, g_free);

  gtk_widget_set_visible (passwords_view->current_section, has_current);
  gtk_widget_set_visible (passwords_view->other_heading, has_current && has_other);
  gtk_widget_set_visible (passwords_view->other_section, has_other);

  if (g_list_length (records))
    ephy_data_view_set_has_data (EPHY_DATA_VIEW (passwords_view->data_view), TRUE);

  passwords_view->records = records;

  on_search_text_changed (passwords_view);
}

static void
populate_model (EphyPasswordsView *self)
{
  g_assert (EPHY_IS_PASSWORDS_VIEW (self));
  g_assert (!ephy_data_view_get_has_data (EPHY_DATA_VIEW (self->data_view)));

  ephy_data_view_set_is_loading (EPHY_DATA_VIEW (self->data_view), TRUE);

  /* Ask for all password records. */
  ephy_password_manager_query (self->manager,
                               NULL, NULL, NULL, NULL, NULL, NULL,
                               FALSE, self->cancellable,
                               populate_model_cb, self);
}

static void
refresh_passwords_cb (EphyPasswordsView *self)
{
  GtkWidget *child;
  GtkRoot *root;
  GtkWidget *focus;

  self->refresh_source_id = 0;

  /* Rebuilding the list discards text the user is currently typing,
   * so postpone the refresh while an entry in the list has focus.
   */
  root = gtk_widget_get_root (GTK_WIDGET (self));
  focus = root ? gtk_root_get_focus (root) : NULL;
  if (focus && GTK_IS_EDITABLE (focus) &&
      (gtk_widget_is_ancestor (focus, self->current_listbox) ||
       gtk_widget_is_ancestor (focus, self->listbox))) {
    schedule_passwords_refresh (self);
    return;
  }

  g_clear_pointer (&self->expanded_record_id, g_free);
  for (child = gtk_widget_get_first_child (self->current_listbox); child; child = gtk_widget_get_next_sibling (child)) {
    if (ADW_IS_EXPANDER_ROW (child) && adw_expander_row_get_expanded (ADW_EXPANDER_ROW (child))) {
      EphyPasswordRecord *record = g_object_get_data (G_OBJECT (child), "record");
      self->expanded_record_id = g_strdup (ephy_password_record_get_id (record));
      break;
    }
  }
  if (!self->expanded_record_id) {
    for (child = gtk_widget_get_first_child (self->listbox); child; child = gtk_widget_get_next_sibling (child)) {
      if (ADW_IS_EXPANDER_ROW (child) && adw_expander_row_get_expanded (ADW_EXPANDER_ROW (child))) {
        EphyPasswordRecord *record = g_object_get_data (G_OBJECT (child), "record");
        self->expanded_record_id = g_strdup (ephy_password_record_get_id (record));
        break;
      }
    }
  }

  ephy_data_view_set_has_data (EPHY_DATA_VIEW (self->data_view), FALSE);
  populate_model (self);
}

static void
schedule_passwords_refresh (EphyPasswordsView *self)
{
  /* Importing a CSV file or merging a sync updates one record per signal,
   * so coalesce bursts into a single refresh.
   */
  if (self->refresh_source_id)
    return;

  self->refresh_source_id = g_timeout_add_once (100, (GSourceOnceFunc)refresh_passwords_cb, self);
  g_source_set_name_by_id (self->refresh_source_id, "[epiphany] refresh_passwords_cb");
}

static void
password_modified_cb (EphyPasswordManager *manager,
                      EphyPasswordRecord  *record,
                      gboolean             is_snapshot,
                      EphyPasswordsView   *self)
{
  schedule_passwords_refresh (self);
}

static void
password_deleted_cb (EphyPasswordManager *manager,
                     EphyPasswordRecord  *record,
                     EphyPasswordsView   *self)
{
  schedule_passwords_refresh (self);
}

static gboolean
password_filter (GtkListBoxRow *row,
                 gpointer       user_data)
{
  EphyPasswordsView *passwords_view = EPHY_PASSWORDS_VIEW (user_data);
  EphyPasswordRecord *record = g_object_get_data (G_OBJECT (row), "record");
  const char *username;
  const char *origin;
  gboolean visible = FALSE;
  const char *search_text = ephy_data_view_get_search_text (EPHY_DATA_VIEW (passwords_view->data_view));

  if (!search_text)
    return TRUE;

  origin = ephy_password_record_get_origin (record);
  username = ephy_password_record_get_username (record);

  if (origin && g_strrstr (origin, search_text))
    visible = TRUE;
  else if (username && g_strrstr (username, search_text))
    visible = TRUE;

  if (visible)
    ephy_data_view_set_has_search_results (EPHY_DATA_VIEW (passwords_view->data_view), TRUE);

  return visible;
}

static int
password_sort (GtkListBoxRow *row1,
               GtkListBoxRow *row2,
               gpointer       user_data)
{
  EphyPasswordsView *self = EPHY_PASSWORDS_VIEW (user_data);
  EphyPasswordRecord *record1 = g_object_get_data (G_OBJECT (row1), "record");
  EphyPasswordRecord *record2 = g_object_get_data (G_OBJECT (row2), "record");
  const char *origin1 = ephy_password_record_get_origin (record1);
  const char *origin2 = ephy_password_record_get_origin (record2);

  if (self->current_origin) {
    gboolean match1 = g_strcmp0 (origin1, self->current_origin) == 0;
    gboolean match2 = g_strcmp0 (origin2, self->current_origin) == 0;

    if (match1 != match2)
      return match1 ? -1 : 1;
  }

  return g_strcmp0 (origin1, origin2);
}

static void
ephy_passwords_view_init (EphyPasswordsView *self)
{
  self->manager = ephy_embed_shell_get_password_manager (EPHY_EMBED_SHELL (ephy_shell_get_default ()));

  gtk_widget_init_template (GTK_WIDGET (self));

  self->cancellable = g_cancellable_new ();

  gtk_list_box_set_filter_func (GTK_LIST_BOX (self->current_listbox), password_filter, self, NULL);
  gtk_list_box_set_sort_func (GTK_LIST_BOX (self->current_listbox), password_sort, self, NULL);
  gtk_list_box_set_filter_func (GTK_LIST_BOX (self->listbox), password_filter, self, NULL);
  gtk_list_box_set_sort_func (GTK_LIST_BOX (self->listbox), password_sort, self, NULL);
  gtk_list_box_set_selection_mode (GTK_LIST_BOX (self->listbox), GTK_SELECTION_NONE);

  g_signal_connect_object (self->manager, "synchronizable-modified",
                           G_CALLBACK (password_modified_cb), self, G_CONNECT_DEFAULT);
  g_signal_connect_object (self->manager, "synchronizable-deleted",
                           G_CALLBACK (password_deleted_cb), self, G_CONNECT_DEFAULT);

  populate_model (self);
}

void
ephy_passwords_show (EphyWindow *window)
{
  GtkWidget *dialog = g_object_new (EPHY_TYPE_PASSWORDS_VIEW, NULL);
  EphyPasswordsView *self = EPHY_PASSWORDS_VIEW (dialog);
  EphyEmbed *embed = ephy_embed_container_get_active_child (EPHY_EMBED_CONTAINER (window));

  if (embed) {
    EphyWebView *web_view = ephy_embed_get_web_view (embed);
    const char *address = ephy_web_view_get_address (web_view);

    if (address)
      self->current_origin = ephy_uri_to_security_origin (address);
  }

  gtk_list_box_invalidate_sort (GTK_LIST_BOX (self->listbox));
  adw_dialog_present (ADW_DIALOG (dialog), GTK_WIDGET (window));
}
