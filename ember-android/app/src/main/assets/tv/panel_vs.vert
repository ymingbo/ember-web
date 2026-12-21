
attribute vec4 a_0;
attribute vec3 a_1;
attribute vec3 a_3;
uniform mat4 u_mvp;
varying vec3 v_normal;
varying vec3 v_color;
varying vec3 v_pos;
void main() {
  v_normal = a_1;
  v_color = a_3;
  v_pos = a_0.xyz;
  gl_Position = u_mvp * a_0;
}