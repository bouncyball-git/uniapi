//go:build linux

/*
 * Copyright (C) 2026 bouncyball
 * Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
 * SPDX-License-Identifier: Apache-2.0
 */

/* The drop test's window to drag from, in a process of its own as a file manager is: its left half
 * gives files, its right half text. The same file in C++'s test and in Go's. */

#include <gtk/gtk.h>

#include <string.h>

#define WIDTH 300
#define HEIGHT 150

#ifdef UNIAPI_GTK4

static GtkWidget* half(const char* name, const char* type, const char* data) {
    GtkWidget* label = gtk_label_new(name);
    GtkDragSource* source = gtk_drag_source_new();
    GBytes* bytes = g_bytes_new(data, strlen(data));
    GdkContentProvider* content = gdk_content_provider_new_for_bytes(type, bytes);
    gtk_drag_source_set_content(source, content);
    gtk_drag_source_set_actions(source, GDK_ACTION_COPY);
    gtk_widget_add_controller(label, GTK_EVENT_CONTROLLER(source));
    gtk_widget_set_size_request(label, WIDTH / 2, HEIGHT);
    g_object_unref(content);
    g_bytes_unref(bytes);
    return label;
}

void drop_source(const char* title, const char* uris) {
    gtk_init();
    GtkWidget* window = gtk_window_new();
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_box_append(GTK_BOX(box), half("files", "text/uri-list", uris));
    gtk_box_append(GTK_BOX(box), half("text", "text/plain", "some text"));
    gtk_window_set_child(GTK_WINDOW(window), box);
    gtk_window_set_decorated(GTK_WINDOW(window), FALSE);
    gtk_window_set_title(GTK_WINDOW(window), title);
    gtk_window_present(GTK_WINDOW(window));
    for (;;) g_main_context_iteration(NULL, TRUE);
}

#else

static void give(GtkWidget* widget, GdkDragContext* context, GtkSelectionData* selection, guint info, guint time, gpointer data) {
    (void)widget;
    (void)context;
    (void)info;
    (void)time;
    gtk_selection_data_set(selection, gtk_selection_data_get_target(selection), 8, (const guchar*)data, (gint)strlen(data));
}

static GtkWidget* half(const char* name, const char* type, const char* data) {
    GtkWidget* box = gtk_event_box_new();
    GtkTargetEntry target = {(gchar*)type, 0, 0};
    gtk_container_add(GTK_CONTAINER(box), gtk_label_new(name));
    gtk_drag_source_set(box, GDK_BUTTON1_MASK, &target, 1, GDK_ACTION_COPY);
    g_signal_connect(box, "drag-data-get", G_CALLBACK(give), (gpointer)data);
    gtk_widget_set_size_request(box, WIDTH / 2, HEIGHT);
    return box;
}

void drop_source(const char* title, const char* uris) {
    gtk_init(NULL, NULL);
    GtkWidget* window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_container_add(GTK_CONTAINER(box), half("files", "text/uri-list", uris));
    gtk_container_add(GTK_CONTAINER(box), half("text", "text/plain", "some text"));
    gtk_container_add(GTK_CONTAINER(window), box);
    gtk_window_set_decorated(GTK_WINDOW(window), FALSE);
    gtk_window_set_title(GTK_WINDOW(window), title);
    gtk_widget_show_all(window);
    gtk_main();
}

#endif
