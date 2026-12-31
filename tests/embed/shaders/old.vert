
#define SCALE 2.0
attribute vec2 a_place;
varying vec2 v_place;
void main() {
    v_place = a_place;              // a comment
    gl_Position = vec4(a_place * SCALE, 0.0, 1.0);
}
