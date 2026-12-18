/* WirePlumber
 *
 * Copyright © 2019-2021 Collabora Ltd.
 *    @author George Kiagiadakis <george.kiagiadakis@collabora.com>
 *
 * SPDX-License-Identifier: MIT
 */

#include <wp/wp.h>
#include <glib-unix.h>
#include <pipewire/keys.h>
#include <stdio.h>
#include <locale.h>

WP_DEFINE_LOCAL_LOG_TOPIC ("wpexec")

#define WP_DOMAIN_DAEMON (wp_domain_daemon_quark ())
static G_DEFINE_QUARK (wireplumber-daemon, wp_domain_daemon);

/* These are the standard exit codes of sysexits.h - see sysexits.h(3head).
   Do not invent new values here; pick an existing EX_* code instead and
   keep the wpexec(1) man page in sync. */
enum WpExitCode
{
  WP_EXIT_OK = 0,           /* EX_OK */
  WP_EXIT_USAGE = 64,       /* EX_USAGE: command line usage error */
  WP_EXIT_UNAVAILABLE = 69, /* EX_UNAVAILABLE: service unavailable */
  WP_EXIT_SOFTWARE = 70,    /* EX_SOFTWARE: internal software error */
};

static gchar * exec_script = NULL;
static gchar *exec_args_s = NULL;
static WpSpaJson *exec_args = NULL;

static gboolean
parse_exec_script_arg (const gchar *option_name, const gchar *value,
    gpointer data, GError **error)
{
  /* the first argument is the script */
  if (!exec_script) {
    exec_script = g_strdup (value);
    return TRUE;
  }

  /* the second argument is a json object with script arguments */
  if (!exec_args) {
    exec_args_s = g_strdup (value);
    exec_args = wp_spa_json_new_wrap_string (exec_args_s);
    if (!exec_args || !wp_spa_json_is_object (exec_args)) {
      g_set_error (error, WP_DOMAIN_DAEMON, WP_EXIT_USAGE,
          "script argument must be a JSON object");
      return FALSE;
    }
  }

  return TRUE;
}

static GOptionEntry entries[] =
{
  { G_OPTION_REMAINING, 0, G_OPTION_FLAG_NONE, G_OPTION_ARG_CALLBACK,
    parse_exec_script_arg, NULL, NULL },
  { NULL }
};

/* WpInitTransition */

struct _WpInitTransition
{
  WpTransition parent;
};

enum {
  STEP_CONNECT = WP_TRANSITION_STEP_CUSTOM_START,
  STEP_LOAD_SETTINGS,
  STEP_LOAD_STREAM_MANAGER,
  STEP_LOAD_STREAM_LINK_MANAGER,
  STEP_LOAD_DEFAULT_STREAMS,
  STEP_LOAD_AUDIO_MIXER,
  STEP_LOAD_LUA_SCRIPTING,
  STEP_LOAD_SCRIPT,
};

G_DECLARE_FINAL_TYPE (WpInitTransition, wp_init_transition,
                      WP, INIT_TRANSITION, WpTransition)
G_DEFINE_TYPE (WpInitTransition, wp_init_transition, WP_TYPE_TRANSITION)

static void
wp_init_transition_init (WpInitTransition * self)
{
}

static guint
wp_init_transition_get_next_step (WpTransition * transition, guint step)
{
  switch (step) {
  case WP_TRANSITION_STEP_NONE:       return STEP_CONNECT;
  case STEP_CONNECT:                  return STEP_LOAD_SETTINGS;
  case STEP_LOAD_SETTINGS:            return STEP_LOAD_STREAM_MANAGER;
  case STEP_LOAD_STREAM_MANAGER:      return STEP_LOAD_STREAM_LINK_MANAGER;
  case STEP_LOAD_STREAM_LINK_MANAGER: return STEP_LOAD_DEFAULT_STREAMS;
  case STEP_LOAD_DEFAULT_STREAMS:     return STEP_LOAD_AUDIO_MIXER;
  case STEP_LOAD_AUDIO_MIXER:         return STEP_LOAD_LUA_SCRIPTING;
  case STEP_LOAD_LUA_SCRIPTING:       return STEP_LOAD_SCRIPT;
  case STEP_LOAD_SCRIPT:              return WP_TRANSITION_STEP_NONE;
  default:
    g_return_val_if_reached (WP_TRANSITION_STEP_ERROR);
  }
}

static void
on_component_loaded (WpCore * core, GAsyncResult * res, WpInitTransition *self)
{
  GError *error = NULL;

  if (!wp_core_load_component_finish (core, res, &error)) {
    wp_transition_return_error (WP_TRANSITION (self), error);
    return;
  }
  wp_transition_advance (WP_TRANSITION (self));
}

static void
on_settings_loaded (WpCore * core, GAsyncResult * res, WpInitTransition *self)
{
  g_autoptr (GError) error = NULL;

  /* scripts can run without the settings, e.g. if wireplumber is not running */
  if (!wp_core_load_component_finish (core, res, &error))
    fprintf (stderr, "Warning: could not load the settings: %s\n",
        error->message);
  wp_transition_advance (WP_TRANSITION (self));
}

static void
load_component (WpInitTransition * self, const gchar * name,
    const gchar * type, WpSpaJson * args, GAsyncReadyCallback callback)
{
  WpCore *core = wp_transition_get_source_object (WP_TRANSITION (self));

  wp_core_load_component (core, name, type, args, NULL, NULL,
      callback ? callback : (GAsyncReadyCallback) on_component_loaded, self);
}

static void
on_core_activated (WpObject * core, GAsyncResult * res,
    WpTransition * transition)
{
  g_autoptr (GError) error = NULL;

  if (!wp_object_activate_finish (core, res, &error)) {
    wp_transition_return_error (transition, g_error_new_literal (
        WP_DOMAIN_DAEMON, WP_EXIT_UNAVAILABLE, error->message));
    return;
  }
  wp_transition_advance (transition);
}

static void
wp_init_transition_execute_step (WpTransition * transition, guint step)
{
  WpInitTransition *self = WP_INIT_TRANSITION (transition);
  WpCore *core = wp_transition_get_source_object (transition);

  switch (step) {
  case STEP_CONNECT:
    wp_object_activate (WP_OBJECT (core), WP_CORE_FEATURE_CONNECTED, NULL,
        (GAsyncReadyCallback) on_core_activated, transition);
    break;

  case STEP_LOAD_SETTINGS: {
    g_autoptr (WpSpaJson) args =
        wp_spa_json_new_from_string ("{ wait-for-metadata = false }");
    load_component (self, "settings-instance", "built-in", args,
        (GAsyncReadyCallback) on_settings_loaded);
    break;
  }

  case STEP_LOAD_STREAM_MANAGER:
    load_component (self, "stream-manager", "built-in", NULL, NULL);
    break;

  case STEP_LOAD_STREAM_LINK_MANAGER:
    load_component (self, "stream-link-manager", "built-in", NULL, NULL);
    break;

  case STEP_LOAD_DEFAULT_STREAMS:
    load_component (self, "default-streams", "built-in", NULL, NULL);
    break;

  case STEP_LOAD_AUDIO_MIXER:
    load_component (self, "audio-mixer", "built-in", NULL, NULL);
    break;

  case STEP_LOAD_LUA_SCRIPTING:
    load_component (self, "libwireplumber-module-lua-scripting", "module",
        NULL, NULL);
    break;

  case STEP_LOAD_SCRIPT:
    load_component (self, exec_script, "script/lua", exec_args, NULL);
    break;

  case WP_TRANSITION_STEP_ERROR:
    break;

  default:
    g_assert_not_reached ();
  }
}

static void
wp_init_transition_class_init (WpInitTransitionClass * klass)
{
  WpTransitionClass * transition_class = (WpTransitionClass *) klass;

  transition_class->get_next_step = wp_init_transition_get_next_step;
  transition_class->execute_step = wp_init_transition_execute_step;
}

/* WpExec */

typedef struct
{
  WpCore *core;
  GMainLoop *loop;
  gint exit_code;
} WpExec;

static void
wpexec_clear (WpExec * self)
{
  g_clear_pointer (&self->loop, g_main_loop_unref);
  g_clear_object (&self->core);
}

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC (WpExec, wpexec_clear)

static gboolean
signal_handler (gpointer data)
{
  WpExec *d = data;
  g_main_loop_quit (d->loop);
  return G_SOURCE_REMOVE;
}

static gboolean
init_start (WpTransition * transition)
{
  wp_transition_advance (transition);
  return G_SOURCE_REMOVE;
}

static void
init_done (WpCore * core, GAsyncResult * res, WpExec * d)
{
  g_autoptr (GError) error = NULL;
  if (!wp_transition_finish (res, &error)) {
    fprintf (stderr, "%s\n", error->message);
    d->exit_code = (error->domain == WP_DOMAIN_DAEMON) ?
        error->code : WP_EXIT_SOFTWARE;
    g_main_loop_quit (d->loop);
  }
}

/* Core.quit() deactivates the core */
static void
on_core_features_changed (WpObject * core, GParamSpec * pspec, GMainLoop * loop)
{
  if (!wp_object_test_active_features (core, WP_CORE_FEATURE_CONNECTED))
    g_main_loop_quit (loop);
}

gint
main (gint argc, gchar **argv)
{
  g_auto (WpExec) d = {0};
  g_autoptr (GOptionContext) context = NULL;
  g_autoptr (GError) error = NULL;

  setlocale (LC_ALL, "");
  setlocale (LC_NUMERIC, "C");
  wp_init (WP_INIT_ALL);

  context = g_option_context_new ("- WirePlumber script interpreter");
  g_option_context_add_main_entries (context, entries, NULL);
  if (!g_option_context_parse (context, &argc, &argv, &error)) {
    fprintf (stderr, "%s\n", error->message);
    return WP_EXIT_USAGE;
  }

  /* init wireplumber core */
  d.loop = g_main_loop_new (NULL, FALSE);
  d.core = wp_core_new (NULL, NULL, wp_properties_new (
          PW_KEY_APP_NAME, "wpexec",
          NULL));
  g_signal_connect_swapped (wp_core_get_connection (d.core), "disconnected",
      G_CALLBACK (g_main_loop_quit), d.loop);
  g_signal_connect (d.core, "notify::active-features",
      G_CALLBACK (on_core_features_changed), d.loop);

  /* watch for exit signals */
  g_unix_signal_add (SIGINT, signal_handler, &d);
  g_unix_signal_add (SIGTERM, signal_handler, &d);
  g_unix_signal_add (SIGHUP, signal_handler, &d);

  /* initialization transition */
  g_idle_add ((GSourceFunc) init_start,
      wp_transition_new (wp_init_transition_get_type (), d.core,
          NULL, (GAsyncReadyCallback) init_done, &d));

  /* run */
  g_main_loop_run (d.loop);
  wp_object_deactivate (WP_OBJECT (d.core), WP_CORE_FEATURE_CONNECTED);
  return d.exit_code;
}
