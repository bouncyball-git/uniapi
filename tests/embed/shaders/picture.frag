#version 300 es
// Copyright: a line that goes.
precision highp   float;   /* and
   a comment over lines */ precision highp int;

#define SQUARE( x )   ( (x) * (x) )   // a macro with an argument
#define HALF (0.5)
#  define LONG   first + \
                 second
#ifdef GL_FRAGMENT_PRECISION_HIGH /* a comment
   that ends on the next line */
#define STEPS 4
#else
#define STEPS 2
#endif

uniform sampler2D u_picture;
uniform float     u_strength;     // looked up by name
in  vec2 v_place;
out vec4 color;

layout ( std140 ) uniform Block { vec4 tint ; float parts [ 2 ] ; } ;

float work ( float first, float second )
{
    int mask = 0x1e - 1;
    float little = 1. - .5, e = 1e-3;
    float minus = first - -second, not_plus = first + +second;
    bool odd = ( mask & 1 ) == 1 && ! ( mask > 3 ) ;
    float value = e - 1.0;
    for ( int i = 0 ; i < STEPS ; i ++ ) value += odd ? LONG : SQUARE( minus ) * HALF ;
    return value / little - not_plus;
}

void main ()
{
    vec4 seen = texture ( u_picture , v_place ) ;
    if ( seen . a < 0.5 )
        discard ;
    else
        color = seen * tint + vec4 ( work ( u_strength , parts [ 1 ] ) ) ;
}
