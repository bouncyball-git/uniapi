// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

// The example's layer on Linux: a GtkGLArea (GTK 4 or 3, as the library), drawn with OpenGL
// through epoxy (as GTK itself) at the display's rate (a tick callback asks for each frame). The
// picture is made with glClear and scissor rectangles alone, so no shaders are needed.

#include "layer.hpp"

#include <epoxy/gl.h>
#include <gtk/gtk.h>

#include <algorithm>
#include <cmath>

namespace {

class GLLayer final : public NativeLayer {
public:
    GLLayer() {
        area_ = GTK_WIDGET(g_object_ref_sink(gtk_gl_area_new()));
        start_ = g_get_monotonic_time();
        g_signal_connect(area_, "render", G_CALLBACK(+[](GtkGLArea*, GdkGLContext*, gpointer self) -> gboolean {
                             static_cast<GLLayer*>(self)->render();
                             return TRUE;
                         }), this);
        tick_ = gtk_widget_add_tick_callback(area_, +[](GtkWidget* widget, GdkFrameClock*, gpointer self) -> gboolean {
            if (static_cast<GLLayer*>(self)->running_) gtk_gl_area_queue_render(GTK_GL_AREA(widget));
            return G_SOURCE_CONTINUE;
        }, this, nullptr);
    }

    ~GLLayer() override {
        gtk_widget_remove_tick_callback(area_, tick_);
        g_signal_handlers_disconnect_by_data(area_, this);
        g_object_unref(area_);
    }

    void* native() override { return area_; }
    void resize(int, int) override {}  // GtkGLArea sizes its own drawing buffer
    void setRunning(bool running) override { running_ = running; }
    long frames() const override { return frames_; }
    std::string api() const override { return "OpenGL (GtkGLArea)"; }

private:
    void render() {
        GLint viewport[4] = {0, 0, 0, 0};
        glGetIntegerv(GL_VIEWPORT, viewport);
        const int width = viewport[2], height = viewport[3];
        const double t = (g_get_monotonic_time() - start_) / 1e6;
        const float h = float(std::fmod(t * 0.05, 1.0));
        glDisable(GL_SCISSOR_TEST);
        glClearColor(0.35f + 0.25f * std::sin(6.2832f * h), 0.25f + 0.2f * std::sin(6.2832f * (h + 0.33f)),
                     0.45f + 0.25f * std::sin(6.2832f * (h + 0.66f)), 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        static const float colours[4][3] = {{1, 0.85f, 0.2f}, {0.2f, 0.9f, 0.6f}, {0.95f, 0.35f, 0.4f}, {0.4f, 0.6f, 1}};
        glEnable(GL_SCISSOR_TEST);
        for (int i = 0; i < 4; ++i) {
            const int bar = std::max(8, width / 12);
            const int x = int(std::fmod(t * (0.12 + 0.07 * i) + i * 0.25, 1.0) * (width + bar)) - bar;
            const int top = int(height * (0.1 + 0.2 * i)), bottom = int(height * (0.25 + 0.2 * i));
            glScissor(x, height - bottom, bar, bottom - top);  // (GL's rows count from the bottom)
            glClearColor(colours[i][0], colours[i][1], colours[i][2], 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
        }
        glDisable(GL_SCISSOR_TEST);
        ++frames_;
    }

    GtkWidget* area_ = nullptr;
    guint tick_ = 0;
    gint64 start_ = 0;
    bool running_ = true;
    long frames_ = 0;
};

}  // namespace

std::unique_ptr<NativeLayer> MakeNativeLayer(std::string&) { return std::make_unique<GLLayer>(); }
