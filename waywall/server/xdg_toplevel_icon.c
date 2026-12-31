#include "server/xdg_toplevel_icon.h"
#include "server/backend.h"
#include "server/buffer.h"
#include "server/ui.h"
#include "server/xdg_shell.h"
#include "util/alloc.h"
#include "util/log.h"
#include <xdg-toplevel-icon-v1-client-protocol.h>
#include <xdg-toplevel-icon-v1-server-protocol.h>

static constexpr int SRV_XDG_TOPLEVEL_ICON_MANAGER_VERSION = 1;

static void
on_buffer_destroy(struct wl_listener *listener, void *data) {
    struct server_xdg_toplevel_icon_buffer *buffer =
        wl_container_of(listener, buffer, on_buffer_destroy);

    wl_resource_post_error(buffer->icon->resource, XDG_TOPLEVEL_ICON_V1_ERROR_NO_BUFFER,
                           "icon buffer destroyed before the icon");
    wl_list_remove(&buffer->on_buffer_destroy.link);
    buffer->icon = nullptr;
}

static void
xdg_toplevel_icon_resource_destroy(struct wl_resource *resource) {
    struct server_xdg_toplevel_icon *icon = wl_resource_get_user_data(resource);
    struct server_xdg_toplevel_icon_buffer *buffer, *tmp;
    wl_list_for_each_safe (buffer, tmp, &icon->buffers, link) {
        if (buffer->icon) {
            wl_list_remove(&buffer->on_buffer_destroy.link);
        }

        wl_list_remove(&buffer->link);

        server_buffer_unref(buffer->buffer);
        free(buffer);
    }

    if (icon->remote) {
        xdg_toplevel_icon_v1_destroy(icon->remote);
    }

    free(icon);
}

static void
xdg_toplevel_icon_destroy(struct wl_client *client, struct wl_resource *resource) {
    wl_resource_destroy(resource);
}

static void
xdg_toplevel_icon_set_name(struct wl_client *client, struct wl_resource *resource,
                           const char *icon_name) {
    struct server_xdg_toplevel_icon *icon = wl_resource_get_user_data(resource);
    if (icon->assigned) {
        wl_resource_post_error(resource, XDG_TOPLEVEL_ICON_V1_ERROR_IMMUTABLE,
                               "the icon has already been assigned to a toplevel");
        return;
    }

    xdg_toplevel_icon_v1_set_name(icon->remote, icon_name);
}

static void
xdg_toplevel_icon_add_buffer(struct wl_client *client, struct wl_resource *resource,
                             struct wl_resource *buffer_resource, int32_t scale) {
    struct server_xdg_toplevel_icon *icon = wl_resource_get_user_data(resource);
    if (icon->assigned) {
        wl_resource_post_error(resource, XDG_TOPLEVEL_ICON_V1_ERROR_IMMUTABLE,
                               "the icon has already been assigned to a toplevel");
        return;
    }

    struct server_buffer *buffer = server_buffer_from_resource(buffer_resource);
    int32_t width, height;
    server_buffer_get_size(buffer, &width, &height);
    if (strcmp(buffer->impl->name, SERVER_BUFFER_SHM) != 0 || width != height) {
        wl_resource_post_error(resource, XDG_TOPLEVEL_ICON_V1_ERROR_INVALID_BUFFER,
                               "the icon buffers must be square wl_shm buffers");
        return;
    }

    struct server_xdg_toplevel_icon_buffer *icon_buffer = zalloc(1, sizeof(*icon_buffer));
    icon_buffer->buffer = server_buffer_ref(buffer);
    icon_buffer->on_buffer_destroy.notify = on_buffer_destroy;
    wl_signal_add(&buffer->events.resource_destroy, &icon_buffer->on_buffer_destroy);
    wl_list_insert(&icon->buffers, &icon_buffer->link);
    icon_buffer->icon = icon;

    xdg_toplevel_icon_v1_add_buffer(icon->remote, buffer->remote, scale);
}

static const struct xdg_toplevel_icon_v1_interface xdg_toplevel_icon_impl = {
    .destroy = xdg_toplevel_icon_destroy,
    .set_name = xdg_toplevel_icon_set_name,
    .add_buffer = xdg_toplevel_icon_add_buffer,
};

static void
xdg_toplevel_icon_manager_resource_destroy(struct wl_resource *resource) {
    // Unused.
}

static void
xdg_toplevel_icon_manager_destroy(struct wl_client *client, struct wl_resource *resource) {
    wl_resource_destroy(resource);
}

static void
xdg_toplevel_icon_manager_create_icon(struct wl_client *client, struct wl_resource *resource,
                                      uint32_t id) {
    struct server_xdg_toplevel_icon_manager *manager = wl_resource_get_user_data(resource);
    struct server_xdg_toplevel_icon *icon = zalloc(1, sizeof(*icon));
    icon->parent = manager;
    icon->remote = xdg_toplevel_icon_manager_v1_create_icon(
        manager->server->backend->xdg_toplevel_icon_manager);
    check_alloc(icon->remote);
    wl_list_init(&icon->buffers);

    icon->resource = wl_resource_create(client, &xdg_toplevel_icon_v1_interface,
                                        SRV_XDG_TOPLEVEL_ICON_MANAGER_VERSION, id);

    wl_resource_set_implementation(icon->resource, &xdg_toplevel_icon_impl, icon,
                                   xdg_toplevel_icon_resource_destroy);
}

static void
xdg_toplevel_icon_manager_set_icon(struct wl_client *client, struct wl_resource *resource,
                                   struct wl_resource *toplevel_resource,
                                   struct wl_resource *icon_resource) {
    struct server_xdg_toplevel_icon_manager *manager = wl_resource_get_user_data(resource);
    struct server_xdg_toplevel *toplevel = server_xdg_toplevel_from_resource(toplevel_resource);
    struct server_xdg_toplevel_icon *icon =
        icon_resource ? wl_resource_get_user_data(icon_resource) : nullptr;

    if (manager->icon && manager->icon != icon) {
        ww_log(LOG_WARN, "icon has already been assigned to a toplevel. received from '%s'",
               toplevel->title);
        return;
    }

    if (icon && icon->assigned) {
        wl_resource_post_error(icon_resource, XDG_TOPLEVEL_ICON_V1_ERROR_IMMUTABLE,
                               "icon has already been assigned to a toplevel");
        return;
    }

    struct server_ui *ui = manager->server->ui;
    xdg_toplevel_icon_manager_v1_set_icon(manager->server->backend->xdg_toplevel_icon_manager,
                                          ui->xdg_toplevel, icon ? icon->remote : nullptr);
    if (ui->configured) {
        wl_surface_commit(ui->root.surface);
    }

    if (icon) {
        icon->assigned = true;

        xdg_toplevel_icon_v1_destroy(icon->remote);
        icon->remote = nullptr;

        manager->icon = icon;
    }
}

static const struct xdg_toplevel_icon_manager_v1_interface xdg_toplevel_icon_manager_impl = {
    .destroy = xdg_toplevel_icon_manager_destroy,
    .create_icon = xdg_toplevel_icon_manager_create_icon,
    .set_icon = xdg_toplevel_icon_manager_set_icon,
};

static void
on_global_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id) {
    ww_assert(version <= SRV_XDG_TOPLEVEL_ICON_MANAGER_VERSION);

    struct server_xdg_toplevel_icon_manager *manager = data;
    struct wl_resource *resource =
        wl_resource_create(client, &xdg_toplevel_icon_manager_v1_interface, version, id);
    check_alloc(resource);

    wl_resource_set_implementation(resource, &xdg_toplevel_icon_manager_impl, manager,
                                   xdg_toplevel_icon_manager_resource_destroy);
}

static void
on_display_destroy(struct wl_listener *listener, void *data) {
    struct server_xdg_toplevel_icon_manager *manager =
        wl_container_of(listener, manager, on_display_destroy);
    wl_global_destroy(manager->global);
    wl_list_remove(&manager->on_display_destroy.link);
    free(manager);
}

struct server_xdg_toplevel_icon_manager *
server_xdg_toplevel_icon_manager_create(struct server *server) {
    struct server_xdg_toplevel_icon_manager *manager = zalloc(1, sizeof(*manager));
    manager->server = server;
    manager->global =
        wl_global_create(server->display, &xdg_toplevel_icon_manager_v1_interface,
                         SRV_XDG_TOPLEVEL_ICON_MANAGER_VERSION, manager, on_global_bind);
    check_alloc(manager->global);

    manager->on_display_destroy.notify = on_display_destroy;
    wl_display_add_destroy_listener(server->display, &manager->on_display_destroy);

    return manager;
}
