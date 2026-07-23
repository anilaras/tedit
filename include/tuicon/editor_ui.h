#ifndef TUICON_EDITOR_UI_H
#define TUICON_EDITOR_UI_H

#include "tuicon/action.h"
#include "tuicon/editor.h"
#include "tuicon/input.h"
#include "tuicon/renderer.h"
#include "tuicon/ui.h"

TuiconAction tuicon_editor_ui_input_action(TuiconUi *ui, TuiconEditor *editor,
                                           const TuiconInputEvent *event);
void tuicon_editor_ui_render(TuiconUi *ui, TuiconEditor *editor, TuiconRenderer *renderer,
                             const TuiconTabLabel *tabs, size_t tab_count, size_t active_tab);

#endif
