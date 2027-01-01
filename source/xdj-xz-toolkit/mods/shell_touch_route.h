/* SPDX-License-Identifier: MIT */
/* The MODERN shell's touch router (shell_runtime.h xz_shrt_touch_route), in a file of its own so that the tests of
   ui_runtime.c can run the real one behind their stand-in shell. Included by shell_runtime_core.c only. */
#ifndef XZ_SHELL_TOUCH_ROUTE_H
#define XZ_SHELL_TOUCH_ROUTE_H
#include "shell_runtime.h"
void xz_shrt_touch_begin(struct xz_shrt_touch *t) { t->owner=XZ_SHRT_T_NONE; }
struct xz_shrt_touch_step xz_shrt_touch_route(struct xz_shrt_touch *t, int owns, int x, int y, int down, int stock_down) {
 struct xz_shrt_touch_step s={0,0,-1,t->x,t->y};
 /* Native releases may clear the coordinates; the release keeps the last ones. */
 if(down||x||y){t->x=x;t->y=y;s.x=x;s.y=y;}
 switch(t->owner){
 case XZ_SHRT_T_NONE:
  if(!down){s.to_stock=!owns;return s;}
  if(!owns){t->owner=XZ_SHRT_T_STOCK;s.to_stock=1;return s;}
  if(stock_down){t->owner=XZ_SHRT_T_SWALLOW;s.release_stock=1;return s;}
  t->owner=XZ_SHRT_T_SHELL;s.event=XZ_SHELL_TOUCH_DOWN;return s;
 case XZ_SHRT_T_SHELL:
  s.event=down?XZ_SHELL_TOUCH_MOVE:XZ_SHELL_TOUCH_UP;
  if(!down)t->owner=XZ_SHRT_T_NONE;
  return s;
 case XZ_SHRT_T_STOCK:
  /* The shell took the screen mid-gesture: end the stock gesture now and keep the rest. */
  if(owns&&down){s.release_stock=stock_down;t->owner=XZ_SHRT_T_SWALLOW;return s;}
  s.to_stock=1;if(!down)t->owner=XZ_SHRT_T_NONE;
  return s;
 case XZ_SHRT_T_SWALLOW:
  if(!down)t->owner=XZ_SHRT_T_NONE;
  return s;
 }
 return s;
}
#endif
