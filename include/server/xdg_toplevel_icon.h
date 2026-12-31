#pragma once

#include "server/server.h"
#include <wayland-server-core.h>
#include <wayland-util.h>

struct server_xdg_toplevel_icon_manager {
    struct wl_global *global;

    struct server *server;
    struct server_xdg_toplevel_icon *icon; // not too many icons

    struct wl_listener on_display_destroy;
};

struct server_xdg_toplevel_icon {
    struct wl_resource *resource;

    struct server_xdg_toplevel_icon_manager *parent;
    struct xdg_toplevel_icon_v1 *remote;

    struct wl_list buffers;
    bool assigned;
};

struct server_xdg_toplevel_icon_buffer {
    struct wl_list link;
    struct server_buffer *buffer;
    struct wl_listener on_buffer_destroy;
    struct server_xdg_toplevel_icon *icon;
};

struct server_xdg_toplevel_icon_manager *
server_xdg_toplevel_icon_manager_create(struct server *server);
