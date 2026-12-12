// The Settings screen on paper (decisions 059 and 060): the panel and title of the main menu, a band
// and arrow for the selected setting, the two actions (sample page, reset) as small buttons side by side, and the
// help text under a line. One text row for each setting (no ruled lines: a text row is the
// height of the line itself).
#include <stdio.h>
#include <string.h>

#include "paper.h"
#include "reader.h"
#include "render.h"
#include "settings.h"

#define FIRST_ROW SETTINGS_FIRST_ROW
#define VALUE_END SETTINGS_VALUE_END // the value ends at this column (x 239, inside the panel)
#define PANEL_H 149      // the panel is y 15 to 163
#define BUTTON_W SETTINGS_BUTTON_W // three buttons side by side
#define BUTTON_H SETTINGS_BUTTON_H
#define BUTTON_Y SETTINGS_BUTTON_Y
#define PREVIEW_X SETTINGS_BUTTON_X0
#define RESET_X SETTINGS_BUTTON_X1
#define ABOUT_X SETTINGS_BUTTON_X2
#define HELP_RULE_Y 151
#define HELP_ROW 19      // one line: the help (or, for the font and the line spacing, the sizes). The eleventh setting took the second line (decision 093)
#define HINT_Y 167       // below the panel, ending at y 174
#define MORE_X 125       // the small triangles that say the list goes on above or below (decision 124): 7 pixels wide,
#define MORE_UP_Y 34     // between the title line (y 31 to 32) and the first row (y 40),
#define MORE_DOWN_Y 128  // and between the last row (ending at y 127) and the buttons (y 132)

// A triangle 7 pixels wide and 4 high, pointing up or down, in the green of the title line.
static void more_mark(Screen screen, int y, bool up) {
	for (int i = 0; i < 4; i++) {
		int w = up ? 2 * i + 1 : 7 - 2 * i;
		render_backdrop_rect(screen, MORE_X + (7 - w) / 2, y + i, w, 1, BD_ACCENT);
	}
}

bool settings_draw(SettingsMenu *m, const Config *c, Screen screen) {
	if (!m->redraw) return false;
	m->redraw = false;

	render_clear(screen);
	paper_begin(screen, PANEL_H);
	paper_title(screen, "Settings");

	// The settings, as many as fit from `top` (the list scrolls, decision 124). Preview, Reset and About are buttons
	// below the list.
	for (int k = 0; k < SETTINGS_VISIBLE; k++) {
		int i = m->top + k;
		if (i >= SETTING_PREVIEW) break;
		int row = FIRST_ROW + k;
		bool selected = i == m->selected;
		Style style = selected ? STYLE_ACCENT : STYLE_NORMAL;

		char value[48], shown[64];
		settings_value_text(m, c, (Setting)i, value, sizeof value);
		if (strlen(value) > 14) value[14] = '\0';
		snprintf(shown, sizeof shown, "< %s >", value);

		if (selected) {
			paper_band(screen, row);
			paper_arrow(screen, row);
		}
		render_puts(screen, 3, row, settings_label((Setting)i), style);
		render_puts(screen, VALUE_END - (int)strlen(shown) + 1, row, shown, style);
	}
	if (m->top > 0) more_mark(screen, MORE_UP_Y, true);
	if (m->top + SETTINGS_VISIBLE < SETTING_PREVIEW) more_mark(screen, MORE_DOWN_Y, false);
	paper_button(screen, PREVIEW_X, BUTTON_Y, BUTTON_W, BUTTON_H, "Preview", m->selected == SETTING_PREVIEW, false, false);
	paper_button(screen, RESET_X, BUTTON_Y, BUTTON_W, BUTTON_H, m->confirm_reset ? "Sure? A" : "Reset",
	             m->selected == SETTING_RESET, false, false);
	paper_button(screen, ABOUT_X, BUTTON_Y, BUTTON_W, BUTTON_H, "About", m->selected == SETTING_ABOUT, false, false);

	// What the selected setting does, under a line.
	render_backdrop_rect(screen, PAPER_RULE_X, HELP_RULE_Y, PAPER_RULE_W, 1, BD_RULE);
	const char *line1, *line2;
	settings_help((Setting)m->selected, &line1, &line2);

	int fw, fh;
	settings_font_size(m, c, &fw, &fh);
	Font chosen = { .width = fw, .height = fh };
	if (m->selected == SETTING_JUSTIFY && font_is_tile(&chosen)) {
		render_puts(screen, 2, HELP_ROW, "This font is not justified.", STYLE_NORMAL); // like the line spacing below
	} else if (m->selected == SETTING_FONT || m->selected == SETTING_LINE) {
		// The size of the font and of the page it gives, with the margins and spacing as set now.
		int w = fw, h = fh;
		Font size = { .width = w, .height = h, .line_gap = c->line_spacing, .safe = config_vmargin_px(c) };
		if (m->selected == SETTING_LINE && font_is_tile(&size)) {
			render_puts(screen, 2, HELP_ROW, "This font ignores spacing.", STYLE_NORMAL);
		} else {
			int cols, rows;
			reader_geometry(&size, c->margin, c->rotate, &cols, &rows);
			char info[40];
			snprintf(info, sizeof info, "Size %dx%d, page %dx%d", w, h, cols, rows);
			render_puts(screen, 2, HELP_ROW, info, STYLE_NORMAL);
		}
	} else {
		render_puts(screen, 2, HELP_ROW, line1, STYLE_DIM);
	}
	(void)line2;

	paper_hint(screen, 12, HINT_Y, "Left/Right change  B back");
	return true;
}
