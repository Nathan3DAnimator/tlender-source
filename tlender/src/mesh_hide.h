// Hiding in Edit Mode (Blender's mesh.hide / mesh.reveal, H / Shift+H / Alt+H): hidden vertices are the ".hide_vert"
// point attribute (mesh_attr.h, so the topology functions, undo and the .tlend keep it) and hidden faces the
// ".hide_poly" of Sculpt Mode (Mesh.sd->hide, shared as in Blender). An edge is hidden when one of its vertices is, or
// when every face it has is hidden. Hidden elements are never selected: selecting skips them, operators leave them
// alone. Object Mode shows the whole mesh; Edit and Sculpt Mode leave the hidden faces out.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "mesh.h"

#define MESH_HIDE_VERT_ATTR ".hide_vert"

bool mesh_hide_any(const Mesh* m);                    // something is hidden
const float* mesh_hidden_verts(const Mesh* m);        // per vertex (nonzero: hidden), NULL: none hidden
const uint8_t* mesh_hidden_faces(const Mesh* m);      // per face, NULL: none hidden
bool mesh_vert_hidden(const Mesh* m, uint32_t v);
bool mesh_face_hidden(const Mesh* m, uint32_t f);     // the face or one of its vertices
// Per edge (Mesh.edges) 1 when hidden; NULL when nothing is hidden (or no memory). The caller frees it.
uint8_t* mesh_hidden_edges(const Mesh* m);

// Hides the selection for the select mode (unselected: everything else, Shift+H): vertices hide the faces and edges
// on them; faces hide their vertices that no visible face or loose edge uses; edges hide the faces on them and the
// vertices left without a visible edge. The hidden elements are deselected. Returns how many vertices + faces hid.
uint32_t mesh_hide(Mesh* m, SelectMode mode, bool unselected);
// Shows everything; the revealed elements become selected when select (Blender's default). Returns how many.
uint32_t mesh_reveal(Mesh* m, bool select);
// Hidden vertices drop out of the selection (after a selection operator that doesn't know them).
void mesh_hide_deselect(Mesh* m);
