// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

// The underlay test on Linux: a drawing area painted one colour (GTK 4 or 3, as the library).
// Pixels can't be read back (Wayland lets no app read the screen): those checks say so.

#include "surface.hpp"

#include <gtk/gtk.h>

namespace {

class GtkSurface final : public Surface {
public:
    explicit GtkSurface(Rgb colour) : colour_(colour) {
        area_ = GTK_WIDGET(g_object_ref_sink(gtk_drawing_area_new()));
        other_ = G_OBJECT(g_object_new(G_TYPE_OBJECT, nullptr));
#ifdef UNIAPI_GTK4
        gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(area_), +[](GtkDrawingArea*, cairo_t* cr, int, int, gpointer self) {
            static_cast<GtkSurface*>(self)->paint(cr);
        }, this, nullptr);
#else
        g_signal_connect(area_, "draw", G_CALLBACK(+[](GtkWidget*, cairo_t* cr, gpointer self) -> gboolean {
                             static_cast<GtkSurface*>(self)->paint(cr);
                             return TRUE;
                         }), this);
#endif
    }

    ~GtkSurface() override {
        g_signal_handlers_disconnect_by_data(area_, this);
        g_object_unref(area_);
        g_object_unref(other_);
    }

    void* native() override { return area_; }
    void* notALayer() override { return other_; }  // a GObject, but not a widget
    void resize(int, int) override { gtk_widget_queue_draw(area_); }

private:
    void paint(cairo_t* cr) {
        cairo_set_source_rgb(cr, colour_.r / 255.0, colour_.g / 255.0, colour_.b / 255.0);
        cairo_paint(cr);
    }

    Rgb colour_;
    GtkWidget* area_ = nullptr;
    GObject* other_ = nullptr;
};

}  // namespace

std::unique_ptr<Surface> MakeSurface(Rgb colour, std::string&) { return std::make_unique<GtkSurface>(colour); }

bool CanReadPixels() { return false; }

Rgb ReadPixel(const std::string&, double, double) { return {-1, -1, -1}; }
