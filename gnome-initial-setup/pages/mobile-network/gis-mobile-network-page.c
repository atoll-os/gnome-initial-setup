/* -*- mode: C; c-file-style: "gnu"; indent-tabs-mode: nil; -*- */
/*
 * Copyright © 2026 Pascal Garber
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
 */

/* Mobile network page {{{1 */

#define PAGE_ID "mobile_network"

#include "config.h"
#include "mobile-network-resources.h"
#include "gis-mobile-network-page.h"
#include "gis-page-header.h"

#include <string.h>
#include <glib/gi18n.h>
#include <gtk/gtk.h>
#include <adwaita.h>
#include <libmm-glib.h>
#include <NetworkManager.h>

/* This page shows only while ModemManager has a modem. It unlocks a SIM
 * that asks for its PIN, and turns mobile data on or off the way GNOME
 * Settings' Mobile Network panel reads and writes it: through the
 * autoconnect flag of the NetworkManager gsm connection that applies to
 * this SIM. Without such a connection (no APN yet) the switch is not
 * shown; it appears once one is added. */

struct _GisMobileNetworkPage
{
  GisPage parent;

  GtkWidget *sim_group;
  GtkWidget *status_row;
  GtkWidget *pin_row;
  GtkWidget *unlock_button;
  GtkWidget *data_group;
  GtkWidget *data_row;

  GCancellable *cancellable;
  MMManager *mm_manager;
  MMObject *mm_object;
  MMModem *modem;
  MMSim *sim;
  NMClient *nm_client;

  gboolean sending_pin;
  gboolean syncing;
  gchar *pin_error;
};

G_DEFINE_TYPE (GisMobileNetworkPage, gis_mobile_network_page, GIS_TYPE_PAGE)

#define PIN_MIN_LENGTH 4
#define PIN_MAX_LENGTH 8

static void sync_page (GisMobileNetworkPage *page);

/* NetworkManager {{{1 */

/* Whether NetworkManager brings this connection up on this SIM: a gsm
 * connection pinned to the SIM, or pinned to no SIM and to this operator
 * or none. */
static gboolean
connection_applies (NMConnection *connection,
                    const gchar  *sim_id,
                    const gchar  *operator_id)
{
  NMSettingGsm *gsm = nm_connection_get_setting_gsm (connection);
  const gchar *pinned;

  if (gsm == NULL)
    return FALSE;

  pinned = nm_setting_gsm_get_sim_id (gsm);
  if (pinned != NULL && *pinned != '\0')
    return g_strcmp0 (pinned, sim_id) == 0;

  pinned = nm_setting_gsm_get_sim_operator_id (gsm);
  return pinned == NULL || *pinned == '\0' || g_strcmp0 (pinned, operator_id) == 0;
}

/* The connections that apply to the SIM, those pinned to it first. */
static GPtrArray *
find_connections (GisMobileNetworkPage *page)
{
  GPtrArray *found = g_ptr_array_new_with_free_func (g_object_unref);
  const GPtrArray *connections;
  const gchar *sim_id, *operator_id;
  guint i, pinned = 0;

  if (page->nm_client == NULL || page->sim == NULL)
    return found;

  sim_id = mm_sim_get_identifier (page->sim);
  operator_id = mm_sim_get_operator_identifier (page->sim);
  connections = nm_client_get_connections (page->nm_client);
  for (i = 0; connections != NULL && i < connections->len; i++)
    {
      NMConnection *connection = g_ptr_array_index (connections, i);
      NMSettingGsm *gsm;

      if (!connection_applies (connection, sim_id, operator_id))
        continue;

      gsm = nm_connection_get_setting_gsm (connection);
      if (nm_setting_gsm_get_sim_id (gsm) != NULL)
        g_ptr_array_insert (found, pinned++, g_object_ref (connection));
      else
        g_ptr_array_add (found, g_object_ref (connection));
    }

  return found;
}

static NMDevice *
find_device (GisMobileNetworkPage *page)
{
  const GPtrArray *devices;
  const gchar *path;
  guint i;

  if (page->nm_client == NULL || page->mm_object == NULL)
    return NULL;

  path = mm_object_get_path (page->mm_object);
  devices = nm_client_get_devices (page->nm_client);
  for (i = 0; devices != NULL && i < devices->len; i++)
    {
      NMDevice *device = g_ptr_array_index (devices, i);

      if (NM_IS_DEVICE_MODEM (device) && g_strcmp0 (nm_device_get_udi (device), path) == 0)
        return device;
    }

  return NULL;
}

static gboolean
data_enabled (GisMobileNetworkPage *page,
              GPtrArray            *connections)
{
  NMDevice *device = find_device (page);
  guint i;

  if (device != NULL && nm_device_get_active_connection (device) != NULL)
    return TRUE;

  for (i = 0; i < connections->len; i++)
    {
      NMSettingConnection *s_con = nm_connection_get_setting_connection (g_ptr_array_index (connections, i));

      if (s_con != NULL && nm_setting_connection_get_autoconnect (s_con))
        return TRUE;
    }

  return FALSE;
}

static void
activated_cb (GObject      *source,
              GAsyncResult *result,
              gpointer      user_data)
{
  g_autoptr(NMActiveConnection) active = NULL;
  g_autoptr(GError) error = NULL;

  active = nm_client_activate_connection_finish (NM_CLIENT (source), result, &error);
  if (active == NULL && !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    g_warning ("Could not turn on mobile data: %s", error->message);
}

static void
disconnected_cb (GObject      *source,
                 GAsyncResult *result,
                 gpointer      user_data)
{
  g_autoptr(GError) error = NULL;

  if (!nm_device_disconnect_finish (NM_DEVICE (source), result, &error) &&
      !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    g_warning ("Could not turn off mobile data: %s", error->message);
}

static void
committed_cb (GObject      *source,
              GAsyncResult *result,
              gpointer      user_data)
{
  g_autoptr(GError) error = NULL;

  if (!nm_remote_connection_commit_changes_finish (NM_REMOTE_CONNECTION (source), result, &error) &&
      !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    g_warning ("Could not save the mobile data connection: %s", error->message);
}

static void
set_autoconnect (GisMobileNetworkPage *page,
                 NMConnection         *connection,
                 gboolean              autoconnect)
{
  NMSettingConnection *s_con = nm_connection_get_setting_connection (connection);

  if (s_con == NULL || nm_setting_connection_get_autoconnect (s_con) == autoconnect)
    return;

  g_object_set (s_con, NM_SETTING_CONNECTION_AUTOCONNECT, autoconnect, NULL);
  nm_remote_connection_commit_changes_async (NM_REMOTE_CONNECTION (connection), TRUE,
                                             page->cancellable, committed_cb, NULL);
}

static void
set_data (GisMobileNetworkPage *page,
          gboolean              enable)
{
  g_autoptr(GPtrArray) connections = find_connections (page);
  NMDevice *device = find_device (page);
  guint i;

  if (connections->len == 0)
    return;

  if (enable)
    {
      NMConnection *connection = g_ptr_array_index (connections, 0);

      set_autoconnect (page, connection, TRUE);
      if (device != NULL && nm_device_get_active_connection (device) == NULL)
        nm_client_activate_connection_async (page->nm_client, connection, device, NULL,
                                             page->cancellable, activated_cb, NULL);
    }
  else
    {
      for (i = 0; i < connections->len; i++)
        set_autoconnect (page, g_ptr_array_index (connections, i), FALSE);
      if (device != NULL && nm_device_get_active_connection (device) != NULL)
        nm_device_disconnect_async (device, page->cancellable, disconnected_cb, NULL);
    }
}

static void
data_toggled_cb (GisMobileNetworkPage *page)
{
  if (page->syncing)
    return;

  set_data (page, adw_switch_row_get_active (ADW_SWITCH_ROW (page->data_row)));
}

static void
nm_client_ready_cb (GObject      *source,
                    GAsyncResult *result,
                    gpointer      user_data)
{
  g_autoptr(GisMobileNetworkPage) page = user_data;
  g_autoptr(GError) error = NULL;
  NMClient *client;

  client = nm_client_new_finish (result, &error);
  if (client == NULL)
    {
      if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        g_warning ("Can't create NetworkManager client, no mobile data switch: %s", error->message);
      return;
    }

  page->nm_client = client;
  g_signal_connect_object (client, "connection-added", G_CALLBACK (sync_page), page, G_CONNECT_SWAPPED);
  g_signal_connect_object (client, "connection-removed", G_CALLBACK (sync_page), page, G_CONNECT_SWAPPED);
  g_signal_connect_object (client, "active-connection-added", G_CALLBACK (sync_page), page, G_CONNECT_SWAPPED);
  g_signal_connect_object (client, "active-connection-removed", G_CALLBACK (sync_page), page, G_CONNECT_SWAPPED);
  sync_page (page);
}

/* The SIM {{{1 */

/* Whether the SIM lets the modem work. PIN2 and PUK2 guard only extras
 * such as fixed dialling, and ModemManager reports them as the lock still
 * required on modems that are registered and connected. */
static gboolean
sim_usable (MMModemLock lock)
{
  return lock == MM_MODEM_LOCK_NONE ||
         lock == MM_MODEM_LOCK_SIM_PIN2 ||
         lock == MM_MODEM_LOCK_SIM_PUK2;
}

static const gchar *
status_text (GisMobileNetworkPage *page,
             MMModemLock           lock)
{
  MMModem3gpp *modem_3gpp;
  const gchar *operator;

  if (mm_modem_get_state (page->modem) == MM_MODEM_STATE_FAILED &&
      mm_modem_get_state_failed_reason (page->modem) == MM_MODEM_STATE_FAILED_REASON_SIM_MISSING)
    return _("No SIM card");
  if (lock == MM_MODEM_LOCK_SIM_PIN)
    return _("Locked");
  if (lock == MM_MODEM_LOCK_SIM_PUK)
    return _("Blocked");
  if (mm_modem_get_state (page->modem) < MM_MODEM_STATE_REGISTERED)
    return _("Searching for a network…");

  modem_3gpp = mm_object_peek_modem_3gpp (page->mm_object);
  operator = modem_3gpp != NULL ? mm_modem_3gpp_get_operator_name (modem_3gpp) : NULL;
  return operator != NULL && *operator != '\0' ? operator : _("Ready");
}

static gchar *
sim_description (GisMobileNetworkPage *page,
                 MMModemLock           lock)
{
  g_autoptr(MMUnlockRetries) retries = NULL;
  guint left = MM_UNLOCK_RETRIES_UNKNOWN;
  g_autofree gchar *tries = NULL;

  if (lock == MM_MODEM_LOCK_SIM_PUK)
    return g_strdup (_("The PIN was entered wrong too often. The PUK that came with the SIM card unblocks it, in Settings."));
  if (lock != MM_MODEM_LOCK_SIM_PIN)
    return NULL;

  retries = mm_modem_get_unlock_retries (page->modem);
  if (retries != NULL)
    left = mm_unlock_retries_get (retries, MM_MODEM_LOCK_SIM_PIN);
  if (left != MM_UNLOCK_RETRIES_UNKNOWN)
    tries = g_strdup_printf (ngettext ("%u attempt left.", "%u attempts left.", left), left);

  if (page->pin_error != NULL)
    return g_strjoin (" ", page->pin_error, tries, NULL);
  return g_strjoin (" ", _("Enter the SIM card’s PIN to use the mobile network."), tries, NULL);
}

static gboolean
pin_valid (const gchar *pin)
{
  gsize len = strlen (pin), i;

  if (len < PIN_MIN_LENGTH || len > PIN_MAX_LENGTH)
    return FALSE;
  for (i = 0; i < len; i++)
    if (!g_ascii_isdigit (pin[i]))
      return FALSE;
  return TRUE;
}

static void
sync_page (GisMobileNetworkPage *page)
{
  g_autoptr(GPtrArray) connections = NULL;
  g_autofree gchar *description = NULL;
  MMModemLock lock;
  const gchar *pin;

  gtk_widget_set_visible (GTK_WIDGET (page), page->modem != NULL);
  if (page->modem == NULL)
    return;

  lock = mm_modem_get_unlock_required (page->modem);
  adw_action_row_set_subtitle (ADW_ACTION_ROW (page->status_row), status_text (page, lock));

  description = sim_description (page, lock);
  adw_preferences_group_set_description (ADW_PREFERENCES_GROUP (page->sim_group), description);

  pin = gtk_editable_get_text (GTK_EDITABLE (page->pin_row));
  gtk_widget_set_visible (page->pin_row, lock == MM_MODEM_LOCK_SIM_PIN && page->sim != NULL);
  gtk_widget_set_sensitive (page->pin_row, !page->sending_pin);
  gtk_widget_set_sensitive (page->unlock_button, !page->sending_pin && pin_valid (pin));

  connections = find_connections (page);
  gtk_widget_set_visible (page->data_group, sim_usable (lock) && connections->len > 0);
  page->syncing = TRUE;
  adw_switch_row_set_active (ADW_SWITCH_ROW (page->data_row), data_enabled (page, connections));
  page->syncing = FALSE;
}

static void
pin_changed_cb (GisMobileNetworkPage *page)
{
  gtk_widget_remove_css_class (page->pin_row, "error");
  sync_page (page);
}

static void
pin_sent_cb (GObject      *source,
             GAsyncResult *result,
             gpointer      user_data)
{
  g_autoptr(GisMobileNetworkPage) page = user_data;
  g_autoptr(GError) error = NULL;

  if (g_cancellable_is_cancelled (page->cancellable))
    return;

  page->sending_pin = FALSE;
  g_clear_pointer (&page->pin_error, g_free);
  if (!mm_sim_send_pin_finish (MM_SIM (source), result, &error))
    {
      g_debug ("The SIM PIN was not taken: %s", error->message);
      page->pin_error = g_strdup (_("Wrong PIN."));
      gtk_widget_add_css_class (page->pin_row, "error");
    }

  gtk_editable_set_text (GTK_EDITABLE (page->pin_row), "");
  sync_page (page);
  if (error != NULL)
    gtk_widget_grab_focus (page->pin_row);
}

static void
unlock_cb (GisMobileNetworkPage *page)
{
  const gchar *pin = gtk_editable_get_text (GTK_EDITABLE (page->pin_row));

  if (page->sim == NULL || page->sending_pin || !pin_valid (pin))
    return;

  page->sending_pin = TRUE;
  mm_sim_send_pin (page->sim, pin, page->cancellable, pin_sent_cb, g_object_ref (page));
  sync_page (page);
}

static void
got_sim_cb (GObject      *source,
            GAsyncResult *result,
            gpointer      user_data)
{
  g_autoptr(GisMobileNetworkPage) page = user_data;
  g_autoptr(GError) error = NULL;
  MMSim *sim;

  sim = mm_modem_get_sim_finish (MM_MODEM (source), result, &error);
  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;
  if (error != NULL)
    g_debug ("No SIM: %s", error->message);

  if (MM_MODEM (source) != page->modem)
    {
      g_clear_object (&sim);
      return;
    }

  g_clear_object (&page->sim);
  page->sim = sim;
  sync_page (page);
}

static void
update_sim (GisMobileNetworkPage *page)
{
  g_clear_object (&page->sim);
  if (page->modem != NULL && mm_modem_get_sim_path (page->modem) != NULL &&
      g_strcmp0 (mm_modem_get_sim_path (page->modem), "/") != 0)
    mm_modem_get_sim (page->modem, page->cancellable, got_sim_cb, g_object_ref (page));
  sync_page (page);
}

/* The modem {{{1 */

static void
set_modem (GisMobileNetworkPage *page,
           MMObject             *object)
{
  if (page->modem != NULL)
    g_signal_handlers_disconnect_by_data (page->modem, page);
  if (page->mm_object != NULL)
    g_signal_handlers_disconnect_by_data (page->mm_object, page);
  g_clear_object (&page->modem);
  g_clear_object (&page->mm_object);
  g_clear_object (&page->sim);
  g_clear_pointer (&page->pin_error, g_free);

  if (object != NULL)
    {
      page->mm_object = g_object_ref (object);
      page->modem = mm_object_get_modem (object);
      g_signal_connect_swapped (page->modem, "notify::unlock-required", G_CALLBACK (sync_page), page);
      g_signal_connect_swapped (page->modem, "notify::unlock-retries", G_CALLBACK (sync_page), page);
      g_signal_connect_swapped (page->modem, "notify::state", G_CALLBACK (sync_page), page);
      g_signal_connect_swapped (page->modem, "notify::sim", G_CALLBACK (update_sim), page);
      g_signal_connect_swapped (page->mm_object, "notify::modem3gpp", G_CALLBACK (sync_page), page);
    }

  update_sim (page);
}

static void
find_modem (GisMobileNetworkPage *page)
{
  g_autolist(GDBusObject) objects = NULL;
  GList *l;

  if (page->mm_manager == NULL)
    return;

  objects = g_dbus_object_manager_get_objects (G_DBUS_OBJECT_MANAGER (page->mm_manager));
  for (l = objects; l != NULL; l = l->next)
    {
      MMObject *object = MM_OBJECT (l->data);

      if (mm_object_peek_modem (object) == NULL)
        continue;
      if (object != page->mm_object)
        set_modem (page, object);
      return;
    }

  if (page->mm_object != NULL)
    set_modem (page, NULL);
}

static void
mm_manager_ready_cb (GObject      *source,
                     GAsyncResult *result,
                     gpointer      user_data)
{
  g_autoptr(GisMobileNetworkPage) page = user_data;
  g_autoptr(GError) error = NULL;
  MMManager *manager;

  manager = mm_manager_new_finish (result, &error);
  if (manager == NULL)
    {
      if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        g_debug ("No ModemManager, no mobile network page: %s", error->message);
      return;
    }

  page->mm_manager = manager;
  g_signal_connect_object (manager, "object-added", G_CALLBACK (find_modem), page, G_CONNECT_SWAPPED);
  g_signal_connect_object (manager, "object-removed", G_CALLBACK (find_modem), page, G_CONNECT_SWAPPED);
  g_signal_connect_object (manager, "interface-added", G_CALLBACK (find_modem), page, G_CONNECT_SWAPPED);
  g_signal_connect_object (manager, "interface-removed", G_CALLBACK (find_modem), page, G_CONNECT_SWAPPED);
  find_modem (page);
}

static void
system_bus_cb (GObject      *source,
               GAsyncResult *result,
               gpointer      user_data)
{
  g_autoptr(GisMobileNetworkPage) page = user_data;
  g_autoptr(GDBusConnection) bus = NULL;
  g_autoptr(GError) error = NULL;

  bus = g_bus_get_finish (result, &error);
  if (bus == NULL)
    {
      if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        g_warning ("No system bus, no mobile network page: %s", error->message);
      return;
    }

  mm_manager_new (bus, G_DBUS_OBJECT_MANAGER_CLIENT_FLAGS_DO_NOT_AUTO_START, page->cancellable,
                  mm_manager_ready_cb, g_object_ref (page));
}

/* The page {{{1 */

static void
gis_mobile_network_page_constructed (GObject *object)
{
  GisMobileNetworkPage *page = GIS_MOBILE_NETWORK_PAGE (object);

  G_OBJECT_CLASS (gis_mobile_network_page_parent_class)->constructed (object);

  /* nothing here holds the setup up: a SIM can be unlocked later, in Settings */
  gis_page_set_complete (GIS_PAGE (page), TRUE);
  gtk_widget_set_visible (GTK_WIDGET (page), FALSE);

  page->cancellable = g_cancellable_new ();
  g_bus_get (G_BUS_TYPE_SYSTEM, page->cancellable, system_bus_cb, g_object_ref (page));
  nm_client_new_async (page->cancellable, nm_client_ready_cb, g_object_ref (page));
}

static void
gis_mobile_network_page_dispose (GObject *object)
{
  GisMobileNetworkPage *page = GIS_MOBILE_NETWORK_PAGE (object);

  g_cancellable_cancel (page->cancellable);
  if (page->modem != NULL)
    g_signal_handlers_disconnect_by_data (page->modem, page);
  if (page->mm_object != NULL)
    g_signal_handlers_disconnect_by_data (page->mm_object, page);
  g_clear_object (&page->sim);
  g_clear_object (&page->modem);
  g_clear_object (&page->mm_object);
  g_clear_object (&page->mm_manager);
  g_clear_object (&page->nm_client);
  g_clear_object (&page->cancellable);
  g_clear_pointer (&page->pin_error, g_free);

  G_OBJECT_CLASS (gis_mobile_network_page_parent_class)->dispose (object);
}

static void
gis_mobile_network_page_locale_changed (GisPage *page)
{
  gis_page_set_title (page, _("Mobile Network"));
}

static void
gis_mobile_network_page_class_init (GisMobileNetworkPageClass *klass)
{
  GisPageClass *page_class = GIS_PAGE_CLASS (klass);
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  gtk_widget_class_set_template_from_resource (widget_class, "/org/gnome/initial-setup/gis-mobile-network-page.ui");

  gtk_widget_class_bind_template_child (widget_class, GisMobileNetworkPage, sim_group);
  gtk_widget_class_bind_template_child (widget_class, GisMobileNetworkPage, status_row);
  gtk_widget_class_bind_template_child (widget_class, GisMobileNetworkPage, pin_row);
  gtk_widget_class_bind_template_child (widget_class, GisMobileNetworkPage, unlock_button);
  gtk_widget_class_bind_template_child (widget_class, GisMobileNetworkPage, data_group);
  gtk_widget_class_bind_template_child (widget_class, GisMobileNetworkPage, data_row);
  gtk_widget_class_bind_template_callback (widget_class, unlock_cb);
  gtk_widget_class_bind_template_callback (widget_class, pin_changed_cb);
  gtk_widget_class_bind_template_callback (widget_class, data_toggled_cb);

  page_class->page_id = PAGE_ID;
  page_class->locale_changed = gis_mobile_network_page_locale_changed;
  object_class->constructed = gis_mobile_network_page_constructed;
  object_class->dispose = gis_mobile_network_page_dispose;
}

static void
gis_mobile_network_page_init (GisMobileNetworkPage *page)
{
  g_type_ensure (GIS_TYPE_PAGE_HEADER);

  gtk_widget_init_template (GTK_WIDGET (page));
}

GisPage *
gis_prepare_mobile_network_page (GisDriver *driver)
{
  return g_object_new (GIS_TYPE_MOBILE_NETWORK_PAGE,
                       "driver", driver,
                       NULL);
}
