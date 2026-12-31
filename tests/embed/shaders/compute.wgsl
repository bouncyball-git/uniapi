// A line that goes.
diagnostic ( off , derivative_uniformity ) ;

/* a comment /* in a comment */ still one */
struct Work {
    @align ( 16 ) scale : f32 ,   // looked up by its place
    parts : array < vec4 < f32 > , 2 > ,
} ;

@group ( 0 ) @binding ( 0 ) var < uniform > work : Work ;
@group ( 0 ) @binding ( 1 ) var < storage , read_write > values : array < f32 > ;

override limit : u32 = 0x1e - 1 ;
const half = 0.5f ;

fn through ( p : ptr < function , f32 > ) -> f32 {
    let nothing : vec2 < f32 > = vec2 < f32 > ( 1. , .5 ) ;
    var up = 1.0 / *p ;          // without the space: a comment
    up = up - - nothing . x ;
    up += f32 ( i32 ( up ) << 2u ) ;
    _ = nothing ;
    return up ;
}

@compute @workgroup_size ( 8 , 8 )
fn main ( @builtin ( global_invocation_id ) id : vec3 < u32 > ) {
    if ( id . x >= limit || id . x >= arrayLength ( & values ) ) { return ; }
    var one = values [ id . x ] * work . scale ;
    let is_less = one < half && ! ( one > work . parts [ 1 ] . y ) ;
    values [ id . x ] = select ( through ( & one ) , one , is_less ) ;
}
