/* -*- Mode: C; tab-width: 2; indent-tabs-mode: nil; c-basic-offset: 2 -*- */
/*
 *  Copyright © 2026 Epiphany Contributors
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

#include "ephy-password-popover.h"

#include <gtk/gtk.h>
#include <pwquality.h>

#define POPOVER_DATA_KEY "ephy-password-popover"

#define EPHY_TYPE_PASSWORD_POPOVER_ROW (ephy_password_popover_row_get_type ())
G_DECLARE_FINAL_TYPE (EphyPasswordPopoverRow, ephy_password_popover_row, EPHY, PASSWORD_POPOVER_ROW, GtkButton)

struct _EphyPasswordPopoverRow {
  GtkButton parent_instance;

  GtkWidget *title_label;
  GtkWidget *origin_label;

  char *username;
};

G_DEFINE_FINAL_TYPE (EphyPasswordPopoverRow, ephy_password_popover_row, GTK_TYPE_BUTTON)

static void
ephy_password_popover_row_finalize (GObject *object)
{
  EphyPasswordPopoverRow *self = EPHY_PASSWORD_POPOVER_ROW (object);

  g_clear_pointer (&self->username, g_free);

  G_OBJECT_CLASS (ephy_password_popover_row_parent_class)->finalize (object);
}

static void
ephy_password_popover_row_class_init (EphyPasswordPopoverRowClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  object_class->finalize = ephy_password_popover_row_finalize;

  gtk_widget_class_set_template_from_resource (widget_class, "/org/gnome/epiphany/gtk/password-popover-row.ui");

  gtk_widget_class_bind_template_child (widget_class, EphyPasswordPopoverRow, title_label);
  gtk_widget_class_bind_template_child (widget_class, EphyPasswordPopoverRow, origin_label);
}

static void
ephy_password_popover_row_init (EphyPasswordPopoverRow *self)
{
  gtk_widget_init_template (GTK_WIDGET (self));
}

static GtkWidget *
ephy_password_popover_row_new (const char *username,
                               const char *hostname)
{
  EphyPasswordPopoverRow *self;

  self = g_object_new (EPHY_TYPE_PASSWORD_POPOVER_ROW, NULL);
  self->username = g_strdup (username);

  gtk_label_set_text (GTK_LABEL (self->title_label), username);
  if (hostname && *hostname)
    gtk_label_set_text (GTK_LABEL (self->origin_label), hostname);
  else
    gtk_widget_set_visible (self->origin_label, FALSE);

  return GTK_WIDGET (self);
}

#define EPHY_TYPE_PASSWORD_POPOVER (ephy_password_popover_get_type ())
G_DECLARE_FINAL_TYPE (EphyPasswordPopover, ephy_password_popover, EPHY, PASSWORD_POPOVER, GtkPopover)

struct _EphyPasswordPopover {
  GtkPopover parent_instance;

  GtkWidget *stack;
  GtkWidget *users_box;
  GtkWidget *password_label;

  EphyWebView *view;
  guint64 frame_id;
  char *password;
};

G_DEFINE_FINAL_TYPE (EphyPasswordPopover, ephy_password_popover, GTK_TYPE_POPOVER)

static char *
generate_secure_password (void)
{
  static pwquality_settings_t *settings = NULL;
  char *result = NULL;
  int ret;

  if (!settings)
    settings = pwquality_default_settings ();

  /* 128 is bits of entropy. See https://security.stackexchange.com/a/257535 */
  ret = pwquality_generate (settings, 128, &result);
  if (ret < 0) {
    g_warning ("Failed to generate secure random password: %s",
               pwquality_strerror (NULL, 0, ret, NULL));
    return NULL;
  }

  return result;
}

static void
on_popover_closed (EphyPasswordPopover *self)
{
  if (self->view && g_object_get_data (G_OBJECT (self->view), POPOVER_DATA_KEY) == self)
    g_object_set_data (G_OBJECT (self->view), POPOVER_DATA_KEY, NULL);

  self->view = NULL;

  if (gtk_widget_get_parent (GTK_WIDGET (self)))
    gtk_widget_unparent (GTK_WIDGET (self));
}

static void
on_view_destroy (GtkWidget           *view,
                 EphyPasswordPopover *self)
{
  self->view = NULL;

  if (gtk_widget_get_parent (GTK_WIDGET (self)))
    gtk_widget_unparent (GTK_WIDGET (self));
}

static void
on_user_row_clicked (EphyPasswordPopoverRow *row,
                     EphyPasswordPopover    *self)
{
  EphyWebView *view = self->view;
  guint64 frame_id = self->frame_id;
  g_autofree char *username = g_strdup (row->username);

  gtk_popover_popdown (GTK_POPOVER (self));
  if (view)
    ephy_web_view_select_password_user (view, frame_id, username);
}

static void
on_manage_passwords_clicked (EphyPasswordPopover *self)
{
  EphyWebView *view = self->view;

  if (!view)
    return;

  ephy_password_popover_dismiss (view);
  gtk_widget_activate_action (GTK_WIDGET (view), "win.passwords", NULL);
}

static void
on_generate_accept_clicked (EphyPasswordPopover *self)
{
  EphyWebView *view = self->view;
  guint64 frame_id = self->frame_id;
  g_autofree char *password = g_strdup (self->password);

  gtk_popover_popdown (GTK_POPOVER (self));
  if (view && password)
    ephy_web_view_fill_generated_password (view, frame_id, password);
}

static void
on_generate_refresh_clicked (EphyPasswordPopover *self)
{
  char *new_password = generate_secure_password ();

  if (!new_password)
    return;

  g_free (self->password);
  self->password = new_password;
  gtk_label_set_text (GTK_LABEL (self->password_label), self->password);
}

static void
ephy_password_popover_finalize (GObject *object)
{
  EphyPasswordPopover *self = EPHY_PASSWORD_POPOVER (object);

  g_clear_pointer (&self->password, g_free);

  G_OBJECT_CLASS (ephy_password_popover_parent_class)->finalize (object);
}

static void
ephy_password_popover_class_init (EphyPasswordPopoverClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  object_class->finalize = ephy_password_popover_finalize;

  gtk_widget_class_set_template_from_resource (widget_class, "/org/gnome/epiphany/gtk/password-popover.ui");

  gtk_widget_class_bind_template_child (widget_class, EphyPasswordPopover, stack);
  gtk_widget_class_bind_template_child (widget_class, EphyPasswordPopover, users_box);
  gtk_widget_class_bind_template_child (widget_class, EphyPasswordPopover, password_label);

  gtk_widget_class_bind_template_callback (widget_class, on_popover_closed);
  gtk_widget_class_bind_template_callback (widget_class, on_manage_passwords_clicked);
  gtk_widget_class_bind_template_callback (widget_class, on_generate_accept_clicked);
  gtk_widget_class_bind_template_callback (widget_class, on_generate_refresh_clicked);
}

static void
ephy_password_popover_init (EphyPasswordPopover *self)
{
  gtk_widget_init_template (GTK_WIDGET (self));
}

void
ephy_password_popover_dismiss (EphyWebView *view)
{
  GtkWidget *existing;

  g_assert (EPHY_IS_WEB_VIEW (view));

  existing = g_object_get_data (G_OBJECT (view), POPOVER_DATA_KEY);
  if (!existing)
    return;

  g_object_set_data (G_OBJECT (view), POPOVER_DATA_KEY, NULL);
  gtk_popover_popdown (GTK_POPOVER (existing));
  if (gtk_widget_get_parent (existing))
    gtk_widget_unparent (existing);
}

static EphyPasswordPopover *
create_popover_for_view (EphyWebView *view,
                         guint64      frame_id,
                         int          element_x,
                         int          element_y,
                         int          element_width,
                         int          element_height)
{
  EphyPasswordPopover *popover;
  GdkRectangle rect;

  ephy_password_popover_dismiss (view);

  popover = g_object_new (EPHY_TYPE_PASSWORD_POPOVER, NULL);
  popover->view = view;
  popover->frame_id = frame_id;

  rect.x = MAX (0, element_x);
  rect.y = MAX (0, element_y);
  rect.width = MAX (1, element_width);
  rect.height = MAX (1, element_height);
  gtk_popover_set_pointing_to (GTK_POPOVER (popover), &rect);

  gtk_widget_set_parent (GTK_WIDGET (popover), GTK_WIDGET (view));
  g_object_set_data (G_OBJECT (view), POPOVER_DATA_KEY, popover);

  g_signal_connect_object (view, "destroy", G_CALLBACK (on_view_destroy), popover, G_CONNECT_DEFAULT);

  return popover;
}

void
ephy_password_popover_show_users (EphyWebView        *view,
                                  guint64             frame_id,
                                  const char         *origin,
                                  const char * const *usernames,
                                  const char         *selected_username,
                                  int                 element_x,
                                  int                 element_y,
                                  int                 element_width,
                                  int                 element_height)
{
  EphyPasswordPopover *popover;
  g_autoptr (GUri) uri = NULL;
  const char *hostname = NULL;

  g_assert (EPHY_IS_WEB_VIEW (view));

  if (!gtk_widget_get_mapped (GTK_WIDGET (view)))
    return;

  if (!usernames || !usernames[0])
    return;

  if (origin) {
    uri = g_uri_parse (origin, G_URI_FLAGS_NONE, NULL);
    if (uri)
      hostname = g_uri_get_host (uri);
  }
  if (!hostname || !*hostname)
    hostname = origin;

  popover = create_popover_for_view (view, frame_id,
                                     element_x, element_y,
                                     element_width, element_height);
  gtk_stack_set_visible_child_name (GTK_STACK (popover->stack), "users");

  for (gsize i = 0; usernames[i] != NULL; i++) {
    GtkWidget *row;

    row = ephy_password_popover_row_new (usernames[i], hostname);
    g_signal_connect (row, "clicked", G_CALLBACK (on_user_row_clicked), popover);
    gtk_box_append (GTK_BOX (popover->users_box), row);

    if (selected_username && g_strcmp0 (usernames[i], selected_username) == 0)
      gtk_popover_set_default_widget (GTK_POPOVER (popover), row);
  }

  gtk_popover_popup (GTK_POPOVER (popover));
}

void
ephy_password_popover_show_generate (EphyWebView *view,
                                     guint64      frame_id,
                                     int          element_x,
                                     int          element_y,
                                     int          element_width,
                                     int          element_height)
{
  EphyPasswordPopover *popover;
  char *password;

  g_assert (EPHY_IS_WEB_VIEW (view));

  if (!gtk_widget_get_mapped (GTK_WIDGET (view)))
    return;

  password = generate_secure_password ();
  if (!password)
    return;

  popover = create_popover_for_view (view, frame_id,
                                     element_x, element_y,
                                     element_width, element_height);
  popover->password = password;

  gtk_label_set_text (GTK_LABEL (popover->password_label), popover->password);
  gtk_stack_set_visible_child_name (GTK_STACK (popover->stack), "generate");

  gtk_popover_popup (GTK_POPOVER (popover));
}
