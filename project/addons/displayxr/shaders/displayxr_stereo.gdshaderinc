// DisplayXR stereo helpers for spatial shaders: per-eye values and stereo
// (side-by-side / top-bottom) images.
//
//   #include "res://addons/displayxr/shaders/displayxr_stereo.gdshaderinc"
//
// The eye is Godot's VIEW_INDEX: 0 = left eye, also in 2D (the runtime shows
// view 0 there); 1 = right eye. VIEW_INDEX exists only inside vertex() and
// fragment(), so the DXR_* macros are used there.

// p_left for the left eye (and in 2D), p_right for the right eye.
#define DXR_STEREO_SELECT(p_left, p_right) (VIEW_INDEX == VIEW_RIGHT ? (p_right) : (p_left))

// This eye's half of a side-by-side image (left eye on the left).
#define DXR_SIDE_BY_SIDE_UV(p_uv) dxr_side_by_side_uv((p_uv), VIEW_INDEX == VIEW_RIGHT)

// This eye's half of a top-bottom image (left eye on top).
#define DXR_TOP_BOTTOM_UV(p_uv) dxr_top_bottom_uv((p_uv), VIEW_INDEX == VIEW_RIGHT)

vec2 dxr_side_by_side_uv(vec2 p_uv, bool p_right_eye) {
	return vec2(p_uv.x * 0.5 + (p_right_eye ? 0.5 : 0.0), p_uv.y);
}

vec2 dxr_top_bottom_uv(vec2 p_uv, bool p_right_eye) {
	return vec2(p_uv.x, p_uv.y * 0.5 + (p_right_eye ? 0.5 : 0.0));
}
