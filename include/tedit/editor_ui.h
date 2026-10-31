#ifndef TEDIT_EDITOR_UI_H
#define TEDIT_EDITOR_UI_H

#include "tedit/action.h"
#include "tedit/editor.h"
#include "tedit/input.h"
#include "tedit/renderer.h"
#include "tedit/ui.h"

TeditAction tedit_editor_ui_input_action(TeditUi *ui, TeditEditor *editor,
                                           const TeditInputEvent *event);
void tedit_editor_ui_render(TeditUi *ui, TeditEditor *editor, TeditRenderer *renderer,
                             const TeditTabLabel *tabs, size_t tab_count, size_t active_tab);

#endif
