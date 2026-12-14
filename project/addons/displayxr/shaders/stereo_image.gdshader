// A stereo photo or video frame on a mesh (for example a QuadMesh): each eye
// sees its half of the image, so the picture has its own depth. In 2D the
// viewer sees the left eye's half.
shader_type spatial;
render_mode unshaded, cull_disabled;

#include "res://addons/displayxr/shaders/displayxr_stereo.gdshaderinc"

uniform sampler2D stereo_image : source_color, filter_linear_mipmap;
uniform int layout : hint_enum("Side by side", "Top-bottom") = 0;
// For images with the right eye first (right-left or bottom-top).
uniform bool swap_eyes = false;

void fragment() {
	bool right_eye = (VIEW_INDEX == VIEW_RIGHT) != swap_eyes;
	vec2 uv = layout == 0 ? dxr_side_by_side_uv(UV, right_eye) : dxr_top_bottom_uv(UV, right_eye);
	ALBEDO = texture(stereo_image, uv).rgb;
}
