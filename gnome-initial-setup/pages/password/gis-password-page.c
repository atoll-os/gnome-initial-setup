/* -*- mode: C; c-file-style: "gnu"; indent-tabs-mode: nil; -*- */
/*
 * Copyright (C) 2012 Red Hat
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License as
 * published by the Free Software Foundation; either version 2 of the
 * License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see <http://www.gnu.org/licenses/>.
 *
 * Written by:
 *     Jasper St. Pierre <jstpierre@mecheye.net>
 */

/* Password page {{{1 */

#define PAGE_ID "password"

#include "config.h"
#include "password-resources.h"
#include "gis-password-page.h"

#include "pw-utils.h"

#include <glib/gi18n.h>
#include <gio/gio.h>
#include <json-glib/json-glib.h>

#include "gis-page-header.h"

#define VALIDATION_TIMEOUT 600
#define COMMAND_MIN_LENGTH 4

struct _GisPasswordPage
{
  GisPage parent;

  GtkWidget *password_entry;
  GtkWidget *confirm_entry;
  GtkWidget *password_strength;
  GtkWidget *password_explanation;
  GtkWidget *confirm_explanation;
  GtkWidget *hint_entry;
  GtkWidget *header;
  GtkWidget *avatar;

  gboolean valid_confirm;
  guint timeout_id;
  const gchar *username;
  gboolean parent_mode;

  /* existing-user mode: the vendor's program that sets the password */
  gchar *command;
  gboolean command_ran;
};

G_DEFINE_TYPE (GisPasswordPage, gis_password_page, GIS_TYPE_PAGE);

typedef enum
{
  PROP_PARENT_MODE = 1,
} GisPasswordPageProperty;

static GParamSpec *obj_props[PROP_PARENT_MODE + 1];

static void
clear_password_validation_error (GtkWidget *entry)
{
  gtk_widget_remove_css_class (entry, "error");
  gtk_accessible_reset_state (GTK_ACCESSIBLE (entry), GTK_ACCESSIBLE_STATE_INVALID);
}

static void
set_password_validation_error (GtkWidget *entry)
{
  gtk_widget_add_css_class (entry, "error");
  gtk_accessible_update_state (GTK_ACCESSIBLE (entry),
                               GTK_ACCESSIBLE_STATE_INVALID,
                               GTK_ACCESSIBLE_INVALID_TRUE,
                               -1);
}

/* In existing-user mode a system can let this page set the running user's
 * password with a program of its own, run as that user with the new password
 * on its standard input and nothing else, exit status 0 when it is set. Such
 * a program can also take a PIN of digits, which pwquality refuses, so the
 * page asks for four characters or more and shows no strength:
 *
 *   [existing_user]
 *   enabled=true
 *   new_user_pages=password
 *   password_command=/usr/libexec/vendor-set-password
 *
 * Without it the page is not offered in that mode.
 */
static gchar *
get_password_command (GisDriver *driver)
{
  g_autofree gchar *command = NULL;

  if (gis_driver_get_mode (driver) != GIS_DRIVER_MODE_EXISTING_USER)
    return NULL;

  command = gis_driver_conf_get_string (driver, "existing_user", "password_command");
  if (command == NULL || *command == '\0')
    return NULL;
  if (!g_path_is_absolute (command)) {
    g_warning ("Ignoring the existing_user password_command %s: not an absolute path", command);
    return NULL;
  }

  return g_steal_pointer (&command);
}

static void
update_header (GisPasswordPage *page)
{
  g_autofree gchar *title = NULL;
  g_autofree gchar *subtitle = NULL;
  const gchar *icon_name;
  gboolean small_screen = FALSE;

  g_object_get (G_OBJECT (page), "small-screen", &small_screen, NULL);

  if (page->command)
    {
      title = g_strdup (_("Choose a Password or PIN"));
      subtitle = g_strdup (_("It unlocks this device. A PIN of four digits or more will do."));
      icon_name = "dialog-password-symbolic";
    }
  else if (!page->parent_mode)
    {
      /* Translators: The placeholder is for the user’s full name. */
      title = g_strdup_printf (_("Set a Password for %s"),
                               gis_driver_get_full_name (GIS_PAGE (page)->driver));
      subtitle = g_strdup (_("Be careful not to lose your password."));
      icon_name = NULL;
    }
  else
    {
      title = g_strdup (_("Set a Parent Password"));
      /* Translators: The placeholder is the full name of the child user on the system. */
      subtitle = g_markup_printf_escaped (_("This password will control access to the parental controls for %s."),
                                          gis_driver_get_full_name (GIS_PAGE (page)->driver));
      icon_name = "org.freedesktop.MalcontentControl-symbolic";
    }

  g_object_set (G_OBJECT (page->header),
                "title", title,
                "subtitle", subtitle,
                "show_icon", !small_screen && icon_name != NULL,
                NULL);

  if (icon_name)
    {
      g_object_set (G_OBJECT (page->header), "icon-name", icon_name, NULL);
      g_object_set (G_OBJECT (page->avatar), "visible", FALSE, NULL);
    }
  else
    {
      GdkPaintable *paintable = gis_driver_get_has_default_avatar (GIS_PAGE (page)->driver) ? NULL :
                                GDK_PAINTABLE (gis_driver_get_avatar (GIS_PAGE (page)->driver));

      g_object_set (G_OBJECT (page->avatar),
                    "visible", !small_screen,
                    "text", gis_driver_get_full_name (GIS_PAGE (page)->driver),
                    "custom-image", paintable, NULL);
    }
}

static void
set_parent_mode (GisPasswordPage *page,
                 gboolean         parent_mode)
{
  g_return_if_fail (GIS_IS_PASSWORD_PAGE (page));

  if (page->parent_mode == parent_mode)
    return;

  page->parent_mode = parent_mode;
  g_object_notify_by_pspec (G_OBJECT (page), obj_props[PROP_PARENT_MODE]);

  update_header (page);
}

static gboolean
page_validate (GisPasswordPage *page)
{
  return page->valid_confirm;
}

static void
update_page_validation (GisPasswordPage *page)
{
  gis_page_set_complete (GIS_PAGE (page), page_validate (page));
}

static void
homed_passwd_done (GObject      *source_object,
                   GAsyncResult *res,
                   gpointer      user_data)
{
  GisPage *page = GIS_PAGE (user_data);
  g_autoptr(GError) error = NULL;

  g_dbus_connection_call_finish (G_DBUS_CONNECTION (source_object), res, &error);
  gis_page_save_complete (page, error);
}

static char *
build_homed_password_record (const char *password)
{
  g_autoptr(JsonBuilder) builder = NULL;
  g_autoptr(JsonNode) node = NULL;

  builder = json_builder_new ();
  json_builder_begin_object (builder);
  json_builder_set_member_name (builder, "password");
  json_builder_begin_array (builder);
  json_builder_add_string_value (builder, password);
  json_builder_end_array (builder);
  json_builder_end_object (builder);
  node = json_builder_get_root (builder);
  return json_to_string (node, FALSE);
}

static void
homed_passwd (GisPage     *gis_page,
              const char *username,
              const char *password)
{
  g_autoptr(GDBusConnection) bus = NULL;
  g_autoptr(GError) error = NULL;
  g_autofree char *new_secret = NULL;
  g_autofree char *old_secret = NULL;

  bus = g_bus_get_sync (G_BUS_TYPE_SYSTEM, NULL, &error);
  if (bus == NULL) {
    gis_page_save_complete (gis_page, error);
    return;
  }

  new_secret = build_homed_password_record (password);
  /* accountsservice creates homed users w/ blank password */
  old_secret = build_homed_password_record ("");

  g_dbus_connection_call (bus,
                          "org.freedesktop.home1",
                          "/org/freedesktop/home1",
                          "org.freedesktop.home1.Manager",
                          "ChangePasswordHome",
                          g_variant_new ("(sss)",
                                         username,
                                         new_secret,
                                         old_secret),
                          NULL,
                          G_DBUS_CALL_FLAGS_NONE,
                          /* crypto can be very slow; let's give ample time */
                          /* 2 Minutes matches systemd's default for slow timeouts in */
                          /* HOME_SLOW_BUS_CALL_TIMEOUT_USEC */
                          2 * G_TIME_SPAN_MINUTE,
                          NULL,
                          homed_passwd_done,
                          gis_page);
}

static void
command_done (GObject      *source_object,
              GAsyncResult *res,
              gpointer      user_data)
{
  g_autoptr(GisPasswordPage) page = GIS_PASSWORD_PAGE (user_data);
  GSubprocess *process = G_SUBPROCESS (source_object);
  g_autoptr(GError) error = NULL;
  g_autofree gchar *stderr_text = NULL;

  if (g_subprocess_communicate_utf8_finish (process, res, NULL, &stderr_text, &error) &&
      !g_subprocess_get_successful (process))
    {
      g_strstrip (stderr_text);
      g_warning ("%s failed: %s", page->command, stderr_text);
      g_set_error (&error, G_SPAWN_EXIT_ERROR, 1,
                   _("The password could not be set: %s"),
                   *stderr_text ? stderr_text : page->command);
    }

  page->command_ran = (error == NULL);
  gis_page_save_complete (GIS_PAGE (page), error);
}

static void
command_save_data (GisPasswordPage *page)
{
  g_autoptr(GSubprocess) process = NULL;
  g_autoptr(GError) error = NULL;

  /* the summary page saves every page each time it is shown */
  if (page->command_ran)
    {
      gis_page_save_complete (GIS_PAGE (page), NULL);
      return;
    }

  process = g_subprocess_new (G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE,
                              &error, page->command, NULL);
  if (process == NULL)
    {
      gis_page_save_complete (GIS_PAGE (page), error);
      return;
    }

  g_subprocess_communicate_utf8_async (process,
                                       gtk_editable_get_text (GTK_EDITABLE (page->password_entry)),
                                       NULL, command_done, g_object_ref (page));
}

static void
gis_password_page_save_data (GisPage  *gis_page)
{
  GisPasswordPage *page = GIS_PASSWORD_PAGE (gis_page);
  ActUser *act_user;
  UmAccountMode account_mode;
  const gchar *password = NULL;

  g_assert (gis_page->driver != NULL);

  if (page->command)
    {
      command_save_data (page);
      return;
    }

  account_mode = gis_driver_get_account_mode (gis_page->driver);

  if (!page->parent_mode)
    gis_driver_get_user_permissions (gis_page->driver, &act_user, &password);
  else
    gis_driver_get_parent_permissions (gis_page->driver, &act_user, &password);

  if (account_mode == UM_ENTERPRISE) {
    g_assert (!page->parent_mode);

    gis_page_save_complete (gis_page, NULL);
    return;
  }

  password = gtk_editable_get_text (GTK_EDITABLE (page->password_entry));

  if (!page->parent_mode)
    gis_driver_set_user_permissions (gis_page->driver, act_user, password);
  else
    gis_driver_set_parent_permissions (gis_page->driver, act_user, password);

  if (act_user_uses_homed (act_user)) {
    homed_passwd (gis_page, act_user_get_user_name (act_user), password);
    return;
  } else if (strlen (password) == 0) {
    act_user_set_password_mode (act_user, ACT_USER_PASSWORD_MODE_NONE);
  } else {
    const gchar *hint = gtk_editable_get_text (GTK_EDITABLE (page->hint_entry));
    g_autofree gchar *sanitized_hint = g_strstrip (g_strdup (hint));
    act_user_set_password (act_user, password, sanitized_hint);
  }

  gis_page_save_complete (gis_page, NULL);
}

static void
gis_password_page_shown (GisPage *gis_page)
{
  GisPasswordPage *page = GIS_PASSWORD_PAGE (gis_page);

  gtk_widget_grab_focus (page->password_entry);
}

static gboolean
validate (GisPasswordPage *page)
{
  const gchar *password;
  const gchar *verify;
  gint strength_level;
  const gchar *hint;
  const gchar *strength_level_hint;
  g_autoptr(GString) announce_message = g_string_new ("");

  g_clear_handle_id (&page->timeout_id, g_source_remove);

  password = gtk_editable_get_text (GTK_EDITABLE (page->password_entry));
  verify = gtk_editable_get_text (GTK_EDITABLE (page->confirm_entry));

  if (page->command)
    {
      /* no strength: two levels, too short or long enough */
      strength_level = strlen (password) >= COMMAND_MIN_LENGTH ? 2 : 1;
      strength_level_hint = "";
      hint = strength_level > 1 || !*password ? "" : _("At least four characters or digits.");
    }
  else
    pw_strength (password, NULL, page->username, &hint, &strength_level, &strength_level_hint);
  if (!page->command && strength_level != gtk_level_bar_get_value (GTK_LEVEL_BAR (page->password_strength)))
    g_string_append_printf (announce_message, _("Password strength: %s."), strength_level_hint);
  gtk_level_bar_set_value (GTK_LEVEL_BAR (page->password_strength), strength_level);
  if (!g_str_equal (hint, gtk_label_get_label (GTK_LABEL (page->password_explanation))))
    g_string_append_printf (announce_message, " %s.", hint);
  if (announce_message->len != 0)
    gtk_accessible_announce (GTK_ACCESSIBLE (page),
                             announce_message->str,
                             GTK_ACCESSIBLE_ANNOUNCEMENT_PRIORITY_MEDIUM);
  gtk_label_set_label (GTK_LABEL (page->password_explanation), hint);

  gtk_label_set_label (GTK_LABEL (page->confirm_explanation), "");
  page->valid_confirm = FALSE;

  if (*password) {
    if (strength_level > 1)
      clear_password_validation_error (page->password_entry);
    else
      set_password_validation_error (page->password_entry);
  }

  if (strlen (password) > 0 && strlen (verify) > 0) {
    page->valid_confirm = (strcmp (password, verify) == 0) &&
                          (!page->command || strength_level > 1);
    if (page->valid_confirm) {
      clear_password_validation_error (page->confirm_entry);
    } else {
      set_password_validation_error (page->confirm_entry);
      gtk_label_set_label (GTK_LABEL (page->confirm_explanation), _("The passwords do not match."));
      gtk_accessible_announce (GTK_ACCESSIBLE (page),
                               _("The passwords do not match."),
                               GTK_ACCESSIBLE_ANNOUNCEMENT_PRIORITY_MEDIUM);
    }
  }

  /*
   * We deliberately don’t validate that the parent password and main user
   * password are different. It’s more feasible that someone would usefully
   * want to set their system up that way, than it is that the parent and child
   * would accidentally choose the same password.
   */

  update_page_validation (page);

  return G_SOURCE_REMOVE;
}

static void
on_focusout (GisPasswordPage *page)
{
  g_return_if_fail (GIS_IS_PASSWORD_PAGE (page));

  validate (page);
}

static void
password_changed (GtkWidget      *entry,
                  GParamSpec     *pspec,
                  GisPasswordPage *page)
{
  g_return_if_fail (GIS_IS_PASSWORD_PAGE (page));

  clear_password_validation_error (entry);
  if (entry == page->password_entry)
    clear_password_validation_error (page->confirm_entry);

  page->valid_confirm = FALSE;
  page->command_ran = FALSE;
  update_page_validation (page);

  g_clear_handle_id (&page->timeout_id, g_source_remove);
  page->timeout_id = g_timeout_add (VALIDATION_TIMEOUT, (GSourceFunc)validate, page);
}

static void
username_changed (GObject *obj, GParamSpec *pspec, GisPasswordPage *page)
{
  page->username = gis_driver_get_username (GIS_DRIVER (obj));

  gtk_widget_set_visible (GTK_WIDGET (page), page->username != NULL);

  clear_password_validation_error (page->password_entry);
  clear_password_validation_error (page->confirm_entry);

  validate (page);
}

static void
full_name_or_avatar_changed (GObject    *obj,
                             GParamSpec *pspec,
                             gpointer    user_data)
{
  GisPasswordPage *page = GIS_PASSWORD_PAGE (user_data);

  update_header (page);
}

static void
confirm (GisPasswordPage *page)
{
  if (page_validate (page))
    gis_assistant_next_page (gis_driver_get_assistant (GIS_PAGE (page)->driver));
}

static void
track_focus_out (GisPasswordPage *page,
                 GtkWidget       *widget)
{
  GtkEventController *focus_controller;

  focus_controller = gtk_event_controller_focus_new ();
  gtk_widget_add_controller (widget, focus_controller);

  g_signal_connect_swapped (focus_controller, "leave", G_CALLBACK (on_focusout), page);
}

static void
gis_password_page_constructed (GObject *object)
{
  GisPasswordPage *page = GIS_PASSWORD_PAGE (object);

  G_OBJECT_CLASS (gis_password_page_parent_class)->constructed (object);

  page->command = get_password_command (GIS_PAGE (page)->driver);
  if (page->command)
    {
      gtk_widget_set_visible (page->password_strength, FALSE);
      gtk_widget_set_visible (page->avatar, FALSE);
    }

  g_signal_connect (page->password_entry, "notify::text",
                    G_CALLBACK (password_changed), page);
  g_signal_connect_swapped (page->password_entry, "activate",
                            G_CALLBACK (confirm), page);
  track_focus_out (page, page->password_entry);

  g_signal_connect (page->confirm_entry, "notify::text",
                    G_CALLBACK (password_changed), page);
  g_signal_connect_swapped (page->confirm_entry, "activate",
                            G_CALLBACK (confirm), page);
  track_focus_out (page, page->confirm_entry);

  g_signal_connect (GIS_PAGE (page)->driver, "notify::username",
                    G_CALLBACK (username_changed), page);
  g_signal_connect (GIS_PAGE (page)->driver, "notify::full-name",
                    G_CALLBACK (full_name_or_avatar_changed), page);
  g_signal_connect (GIS_PAGE (page)->driver, "notify::avatar",
                    G_CALLBACK (full_name_or_avatar_changed), page);
  g_signal_connect (GIS_PAGE (page)->driver, "notify::has-default-avatar",
                    G_CALLBACK (full_name_or_avatar_changed), page);

  g_signal_connect (page, "notify::small-screen",
                    G_CALLBACK (update_header), NULL);

  validate (page);
  update_header (page);
  gtk_accessible_update_relation (GTK_ACCESSIBLE (page),
                                  GTK_ACCESSIBLE_RELATION_LABELLED_BY,
                                  page->header, NULL, -1);

  gtk_widget_set_visible (GTK_WIDGET (page), TRUE);
}

static void
gis_password_page_get_property (GObject    *object,
                                guint       prop_id,
                                GValue     *value,
                                GParamSpec *pspec)
{
  GisPasswordPage *page = GIS_PASSWORD_PAGE (object);

  switch ((GisPasswordPageProperty) prop_id)
    {
    case PROP_PARENT_MODE:
      g_value_set_boolean (value, page->parent_mode);
      break;
    }
}

static void
gis_password_page_set_property (GObject      *object,
                                guint         prop_id,
                                const GValue *value,
                                GParamSpec   *pspec)
{
  GisPasswordPage *page = GIS_PASSWORD_PAGE (object);

  switch ((GisPasswordPageProperty) prop_id)
    {
    case PROP_PARENT_MODE:
      set_parent_mode (page, g_value_get_boolean (value));
      break;
    }
}

static void
gis_password_page_finalize (GObject *object)
{
  g_free (GIS_PASSWORD_PAGE (object)->command);

  G_OBJECT_CLASS (gis_password_page_parent_class)->finalize (object);
}

static void
gis_password_page_dispose (GObject *object)
{
  if (GIS_PAGE (object)->driver) {
    g_signal_handlers_disconnect_by_func (GIS_PAGE (object)->driver,
                                          username_changed, object);
    g_signal_handlers_disconnect_by_func (GIS_PAGE (object)->driver,
                                          full_name_or_avatar_changed, object);
  }

  G_OBJECT_CLASS (gis_password_page_parent_class)->dispose (object);
}

static void
gis_password_page_locale_changed (GisPage *page)
{
  gis_page_set_title (GIS_PAGE (page), _("Password"));
}

static void
gis_password_page_class_init (GisPasswordPageClass *klass)
{
  GisPageClass *page_class = GIS_PAGE_CLASS (klass);
  GObjectClass *object_class = G_OBJECT_CLASS (klass);

  gtk_widget_class_set_template_from_resource (GTK_WIDGET_CLASS (klass), "/org/gnome/initial-setup/gis-password-page.ui");

  gtk_widget_class_bind_template_child (GTK_WIDGET_CLASS (klass), GisPasswordPage, password_entry);
  gtk_widget_class_bind_template_child (GTK_WIDGET_CLASS (klass), GisPasswordPage, confirm_entry);
  gtk_widget_class_bind_template_child (GTK_WIDGET_CLASS (klass), GisPasswordPage, password_strength);
  gtk_widget_class_bind_template_child (GTK_WIDGET_CLASS (klass), GisPasswordPage, password_explanation);
  gtk_widget_class_bind_template_child (GTK_WIDGET_CLASS (klass), GisPasswordPage, confirm_explanation);
  gtk_widget_class_bind_template_child (GTK_WIDGET_CLASS (klass), GisPasswordPage, hint_entry);
  gtk_widget_class_bind_template_child (GTK_WIDGET_CLASS (klass), GisPasswordPage, header);
  gtk_widget_class_bind_template_child (GTK_WIDGET_CLASS (klass), GisPasswordPage, avatar);

  page_class->page_id = PAGE_ID;
  page_class->locale_changed = gis_password_page_locale_changed;
  page_class->save_data = gis_password_page_save_data;
  page_class->shown = gis_password_page_shown;

  object_class->constructed = gis_password_page_constructed;
  object_class->get_property = gis_password_page_get_property;
  object_class->set_property = gis_password_page_set_property;
  object_class->dispose = gis_password_page_dispose;
  object_class->finalize = gis_password_page_finalize;

  /**
   * GisPasswordPage:parent-mode:
   *
   * If %FALSE (the default), this page will collect a password for the main
   * user account. If %TRUE, it will collect a password for controlling access
   * to parental controls — this will affect where the password is stored, and
   * the appearance of the page.
   *
   * Since: 3.36
   */
  obj_props[PROP_PARENT_MODE] =
    g_param_spec_boolean ("parent-mode", NULL, NULL,
                          FALSE,
                          G_PARAM_STATIC_STRINGS | G_PARAM_READWRITE | G_PARAM_CONSTRUCT_ONLY);

  g_object_class_install_properties (object_class, G_N_ELEMENTS (obj_props), obj_props);

  gis_add_style_from_resource ("/org/gnome/initial-setup/gis-password-page.css");
}

static void
gis_password_page_init (GisPasswordPage *page)
{
  g_type_ensure (GIS_TYPE_PAGE_HEADER);

  gtk_widget_init_template (GTK_WIDGET (page));
}

GisPage *
gis_prepare_password_page (GisDriver *driver)
{
  g_autofree gchar *command = get_password_command (driver);

  if (gis_driver_get_mode (driver) == GIS_DRIVER_MODE_EXISTING_USER && command == NULL)
    return NULL;

  return g_object_new (GIS_TYPE_PASSWORD_PAGE,
                       "driver", driver,
                       NULL);
}

GisPage *
gis_prepare_parent_password_page (GisDriver *driver)
{
  /* Skip prompting for the parent password if parental controls aren’t enabled. */
  if (!gis_driver_get_parental_controls_enabled (driver))
    return NULL;

  return g_object_new (GIS_TYPE_PASSWORD_PAGE,
                       "driver", driver,
                       "parent-mode", TRUE,
                       NULL);
}
