/* Wayland compositor running on top of an X serer.

Copyright (C) 2022 to various contributors.

This file is part of 12to11.

12to11 is free software: you can redistribute it and/or modify it
under the terms of the GNU General Public License as published by the
Free Software Foundation, either version 3 of the License, or (at your
option) any later version.

12to11 is distributed in the hope that it will be useful, but WITHOUT
ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License
for more details.

You should have received a copy of the GNU General Public License
along with 12to11.  If not, see <https://www.gnu.org/licenses/>.  */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <time.h>
#include <locale.h>
#include <signal.h>
#include <unistd.h>
#include <execinfo.h>

#include "compositor.h"

/* Temporary crash handler: print a backtrace to stderr (which is
   redirected to 12to11.log by run-brave-wayland.sh) before dying, so
   that crashes on display hotplug can be diagnosed without gdb.

   Termination signals (SIGTERM, SIGINT and SIGHUP) are logged as
   well, because a process killed by a service manager or a session
   teardown otherwise disappears without leaving any trace and looks
   exactly like a crash.  */

static void
PrintCrashBacktrace (int signal)
{
  void *buffer[64];
  int count;

  static const char header[]
    = "\n*** 12to11 crashed, backtrace follows ***\n";
  static const char footer[]
    = "*** end backtrace ***\n";

  write (STDERR_FILENO, header, sizeof header - 1);

  count = backtrace (buffer, 64);
  backtrace_symbols_fd (buffer, count, STDERR_FILENO);

  write (STDERR_FILENO, footer, sizeof footer - 1);
  _exit (128 + signal);
}

static void
PrintTermination (int signal)
{
  char digits[8];
  int count, i, original;

  static const char prefix[]
    = "\n*** 12to11 terminated by signal ";

  /* stdio is not async-signal-safe, so format the number by hand.  */
  original = signal;
  count = 0;

  do
    {
      digits[count++] = '0' + signal % 10;
      signal /= 10;
    }
  while (signal > 0);

  write (STDERR_FILENO, prefix, sizeof prefix - 1);

  /* The digits were collected in reverse order.  */
  for (i = count - 1; i >= 0; --i)
    write (STDERR_FILENO, &digits[i], 1);

  write (STDERR_FILENO, " ***\n", 5);
  _exit (128 + original);
}

static void
InstallCrashHandler (void)
{
  struct sigaction action;
  stack_t stack;
  static char alternate_stack[64 * 1024];

  /* Give the handlers an alternate stack, so that a fault caused by
     stack exhaustion can still be reported.  */
  stack.ss_sp = alternate_stack;
  stack.ss_size = sizeof alternate_stack;
  stack.ss_flags = 0;
  sigaltstack (&stack, NULL);

  memset (&action, 0, sizeof action);
  action.sa_handler = PrintCrashBacktrace;
  sigemptyset (&action.sa_mask);
  action.sa_flags = SA_RESETHAND | SA_ONSTACK;

  sigaction (SIGSEGV, &action, NULL);
  sigaction (SIGABRT, &action, NULL);
  sigaction (SIGBUS, &action, NULL);
  sigaction (SIGFPE, &action, NULL);
  sigaction (SIGILL, &action, NULL);

  /* Termination signals do not produce a core dump, but knowing that
     they were received distinguishes a kill from a crash.  */
  action.sa_handler = PrintTermination;

  sigaction (SIGTERM, &action, NULL);
  sigaction (SIGINT, &action, NULL);
  sigaction (SIGHUP, &action, NULL);
}


/* Globals.  */
Compositor compositor;

static void
DetermineServerTime (void)
{
  Time server_time;
  struct timespec clock_spec;
  uint64_t clock_ms, truncated;

  /* Try to determine if the X server time is the same as the
     monotonic time.  If it is not, certain features such as "active"
     frame synchronization will not be available.  */

  clock_gettime (CLOCK_MONOTONIC, &clock_spec);
  server_time = XLGetServerTimeRoundtrip ();

  /* Convert the monotonic time to milliseconds.  */

  if (IntMultiplyWrapv (clock_spec.tv_sec, 1000, &clock_ms))
    goto overflow;

  if (IntAddWrapv (clock_ms, clock_spec.tv_nsec / 1000000,
		   &clock_ms))
    goto overflow;

  /* Truncate the time to 32 bits.  */
  truncated = clock_ms;

  /* Compare the clock time with the server time.  */
  if (llabs ((long long) server_time - (long long) truncated) <= 5)
    /* Since the difference between the server time and the monotonic
       time is less than 5 ms, the server time is most likely the
       monotonic time.  */
    compositor.server_time_monotonic = True;
  else
    {
    overflow:
      compositor.server_time_monotonic = False;
      fprintf (stderr, "Warning: the X server time does not seem to"
	       " be synchronized with the monotonic time.  Multiple"
	       " subsurfaces may be displayed at a reduced maximum"
	       " frame rate.\n");
    }
}

static void
HandleCmdline (Display *dpy, const char *socket, int argc, char **argv)
{
  int i;
  XrmDatabase rdb, initial_rdb;

  /* Set the default resource and class names.  */
  compositor.resource_name = "12to11";
  compositor.app_name = "12to11";

  if (argc < 2)
    /* There are no arguments to handle.  */
    return;

  /* Obtain the resource database.  */
  initial_rdb = rdb = XrmGetDatabase (dpy);

  /* Determine the instance name based on the executable.  First,
     remove any leading directory separator from argv[0].  */
  compositor.app_name = strrchr (argv[0], '/');

  /* If no directory separator was present, just use it.  */
  if (!compositor.app_name)
    compositor.app_name = argv[0];
  else
    /* Otherwise, strip the trailing '/'.  */
    compositor.app_name = compositor.app_name + 1;

  for (i = 1; i < argc; ++i)
    {
      if (!strcmp (argv[i], "-help"))
	{
	print_usage:
	  fprintf (stderr,
		   "usage: %s [-name name] [-class class] [-printsocket]"
		   " [-xrm resourcestring...]\n",
		   argv[0]);
	  exit (!strcmp (argv[i], "-help") ? 0 : 1);
	}
      else if (!strcmp (argv[i], "-class"))
	{
	  if (i + 1 >= argc)
	    {
	      fprintf (stderr, "%s: option -class requires a value\n",
		       argv[0]);
	      exit (1);
	    }

	  compositor.resource_name = argv[++i];
	}
      else if (!strcmp (argv[i], "-name"))
	{
	  if (i + 1 >= argc)
	    {
	      fprintf (stderr, "%s: option -name requires a value\n",
		       argv[0]);
	      exit (1);
	    }

	  compositor.app_name = argv[++i];
	}
      else if (!strcmp (argv[i], "-xrm"))
	{
	  if (i + 1 >= argc)
	    {
	      fprintf (stderr, "%s: option -xrm requires a value\n",
		       argv[0]);
	      exit (1);
	    }

	  XrmPutLineResource (&rdb, argv[++i]);
	}
      else if (!strcmp (argv[i], "-printsocket"))
	puts (socket);
      else
	{
	  fprintf (stderr, "%s: bad command line option \"%s\"\n",
		   argv[0], argv[1]);
	  goto print_usage;
	}
    }

  /* In case XrmPutLineResource created a new database, set it as the
     display's resource database.  */
  if (rdb != initial_rdb)
    XrmSetDatabase (dpy, rdb);
}

static void
XLMain (int argc, char **argv)
{
  Display *dpy;
  struct wl_display *wl_display;
  const char *socket;
  char socket_name[64];
  int i;

  /* Set the locale.  */
  setlocale (LC_ALL, "");

  /* Initialize Xlib threads.  */
  XInitThreads ();

  dpy = XOpenDisplay (NULL);
  wl_display = wl_display_create ();

  if (!dpy || !wl_display)
    {
      fprintf (stderr, "Display initialization failed\n");
      exit (1);
    }

  /* Do not create the default "wayland-0" socket.  GTK's Wayland backend
     falls back to that name when WAYLAND_DISPLAY is unset, so its mere
     presence makes every GTK application on this X11 session try to use the
     translator as its compositor (settings dialogs, panel plugins, display
     configuration, ...).  A private name keeps 12to11 invisible to clients
     that have not explicitly selected it through WAYLAND_DISPLAY.  */
  socket = NULL;

  for (i = 0; i < 64; ++i)
    {
      snprintf (socket_name, sizeof socket_name, "wayland-12to11-%d", i);

      if (wl_display_add_socket (wl_display, socket_name) == 0)
	{
	  socket = socket_name;
	  break;
	}
    }

  if (!socket)
    {
      fprintf (stderr, "Unable to add socket to Wayland display\n");
      exit (1);
    }

  /* Call XGetDefault with some dummy values to have the resource
     database set up.  */
  XrmInitialize ();
  XGetDefault (dpy, "dummmy", "value");

  /* Parse command-line arguments.  */
  HandleCmdline (dpy, socket, argc, argv);

  compositor.display = dpy;
  compositor.conn = XGetXCBConnection (dpy);
  compositor.wl_display = wl_display;
  compositor.wl_socket = socket;
  compositor.wl_event_loop
    = wl_display_get_event_loop (wl_display);

  /* Initialize server time tracking very early.  */
  InitTime ();

  InitXErrors ();
  SubcompositorInit ();
  InitSelections ();

  XLInitTimers ();
  XLInitAtoms ();

  /* Initialize renderers immediately after timers and atoms are set
     up.  */
  InitRenderers ();

  XLInitRROutputs ();
  XLInitCompositor ();
  XLInitSurfaces ();
  XLInitShm ();
  XLInitXdgWM ();
  XLInitXdgSurfaces ();
  XLInitXdgToplevels ();
  XLInitFrameClock ();
  XLInitSubsurfaces ();
  XLInitSeats ();
  XLInitDataDevice ();
  XLInitPopups ();
  XLInitDmabuf ();
  XLInitXData ();
  XLInitXSettings ();
  XLInitIconSurfaces ();
  XLInitPrimarySelection ();
  XLInitExplicitSynchronization ();
  XLInitWpViewporter ();
  XLInitFractionalScale ();
  XLInitDecoration ();
  XLInitTextInput ();
  XLInitSinglePixelBuffer ();
  XLInitDrmLease ();
  XLInitPointerConstraints ();
  XLInitRelativePointer ();
  XLInitKeyboardShortcutsInhibit ();
  XLInitIdleInhibit ();
  XLInitPointerGestures ();
  XLInitXdgActivation ();
  XLInitTearingControl ();
  XLInitTest ();

  /* This has to come after the rest of the initialization.  */
  DetermineServerTime ();
  XLRunCompositor ();
}

int
main (int argc, char **argv)
{
  InstallCrashHandler ();
  XLMain (argc, argv);
  return 0;
}
