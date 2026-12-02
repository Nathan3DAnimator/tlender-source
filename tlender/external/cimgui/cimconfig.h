#undef NDEBUG
// Tlender: a failed IM_ASSERT ends in a crash report with the expression and the line (src/crashlog.c), not in the
// CRT's assert box.
#ifdef __cplusplus
extern "C"
#endif
void tl_imgui_assert_fail(const char* expr, const char* file, int line);
#define IM_ASSERT(_EXPR) ((_EXPR) ? (void)0 : tl_imgui_assert_fail(#_EXPR, __FILE__, __LINE__))
// Tlender: the text typed in a number field (a click or Ctrl+click on a drag field, a slider) goes through the
// expression evaluator with units and the "#expr" quick drivers (src/ui_expr.c). format: the field's own, with its
// unit ("%.3f m"); bb: the field. Returns -1 to let ImGui parse it, 0 when it kept the value, 1 when it set it.
#ifdef __cplusplus
extern "C"
#endif
int tl_imgui_temp_input_apply(const char* buf, int data_type, void* p_data, const char* format, float x0, float y0,
                              float x1, float y1);
// Tlender: Blender's soft and hard ranges of a number field (src/num_limits.h). DragScalar asks for the hard range of
// every field (lo..hi: the range it is drawn with, the soft one; lo >= hi: none): a typed value is clamped to the hard
// range, a drag to the soft one widened to the value the field has. num_limits_group: the fields of a DragScalarN.
#ifdef __cplusplus
extern "C" {
int num_limits_field(double lo, double hi, int flags, double* hlo, double* hhi);
void num_limits_group(bool on);
}
#endif
