// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Load a linear gamma ramp through XF86VidMode, the interface Wine uses.
// The X server keeps that ramp apart from the RandR one, so "xrandr --gamma"
// neither shows nor resets it.

#include <stdio.h>
#include <stdlib.h>

#include <X11/Xlib.h>
#include <X11/extensions/xf86vmode.h>

int main(void)
{
  Display* dpy = XOpenDisplay(NULL);
  if (!dpy) {
    fprintf(stderr, "reset-gamma: cannot open display\n");
    return EXIT_FAILURE;
  }

  int const screen = DefaultScreen(dpy);
  int size = 0;
  if (!XF86VidModeGetGammaRampSize(dpy, screen, &size) || size < 2) {
    fprintf(stderr, "reset-gamma: display has no gamma ramp\n");
    return EXIT_FAILURE;
  }

  unsigned short* ramp = malloc(sizeof(*ramp) * (size_t)size);
  if (!ramp) {
    return EXIT_FAILURE;
  }
  for (int i = 0; i < size; ++i) {
    ramp[i] = (unsigned short)(i * 65535L / (size - 1));
  }

  int const ok = XF86VidModeSetGammaRamp(dpy, screen, size, ramp, ramp, ramp);
  free(ramp);
  XCloseDisplay(dpy);

  if (!ok) {
    fprintf(stderr, "reset-gamma: failed to set gamma ramp\n");
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
