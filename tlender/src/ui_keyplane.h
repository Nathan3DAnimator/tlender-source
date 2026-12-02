// The key's image plane in the interface (keyplane.h): the clip editor's Scene tab panel and its Solve menu item.
#pragma once
#include "app.h"

// The panel "Recorte na câmera": the mask and layer, "Recorte -> plano na câmera", the active plane's settings and its
// areas.
void ui_keyplane_panel(App* app);
// The operator: the panel's mask (else the active one) -> a plane on the tracking camera (undo step, selects it).
void app_keyplane_from_mask(App* app);
