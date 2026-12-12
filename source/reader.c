#include "reader.h"
#include "picture.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pixbuf.h"

void reader_geometry(const Font *font, int margin, bool rotated, int *cols, int *rows) {
	// The grid: 32 by 24 8x8 tiles for a tile font (24 by 32 when rotated), otherwise
	// as many cells as fit in the 256 by 192 pixel screen, which pixbuf.c works out.
	int grid_cols, grid_rows;
	if (font_is_tile(font)) {
		int safe_rows = font_safe_tile_rows(font); // tile rows kept free at the top and the bottom (decision 062)
		grid_cols = rotated ? 24 - 2 * safe_rows : 32;
		grid_rows = (rotated ? 32 : 24 - 2 * safe_rows) / (font->height / 8);
	} else {
		grid_cols = pix_cols(font, rotated);
		grid_rows = pix_rows(font, rotated);
	}

	if (margin < 0) margin = 0;
	*cols = grid_cols - 2 * margin;
	if (*cols > LAYOUT_COLS_MAX) *cols = LAYOUT_COLS_MAX;
	if (*cols < 8) *cols = 8; // never narrower than a few words
	*rows = grid_rows - 1; // the status row
	if (*rows > LAYOUT_ROWS_MAX) *rows = LAYOUT_ROWS_MAX;
}

#define READER_STEP_BYTES (8 * 1024) // how much more of a window is read when a page is needed that is not laid out yet
// How much is read in one idle step (finishing a window, counting the pages of the rest of the book). A step has to be
// short: keys are only looked at between steps, and a quick tap in the middle of a long one is lost (decision 113).
#define READER_IDLE_BYTES (4 * 1024)

static Page scratch; // used while counting pages, too big for the stack

// The chapter being counted in the background, between steps (decision 055). It has a buffer of its
// own, so it does not disturb the pages being read.
static ChapterText counter;
static bool counter_open;
static int counter_chapter;
static uint32_t counter_sum;

static void counter_close(void) {
	if (counter_open) ct_close(&counter);
	counter_open = false;
}

// The page counts of chapters are only right for the layout they were made with.
static void forget_pages(Reader *r) {
	counter_close();
	if (!r->chapter_pages) return;
	for (int i = 0; i <= r->book.chapter_count; i++) {
		if (r->chapter_pages[i] != READER_NO_TEXT) r->chapter_pages[i] = 0; // having no text does not depend on the layout
	}
	memset(r->window_pages, 0, sizeof r->window_pages);
	r->windows_chapter = -1;
}

// The pages of the current window are laid out as far as its text has been read (decision 111). A page is
// final once it is full (it does not depend on what follows) or the window is complete: the page at the end of
// the text read so far may still grow when more is read, so it waits in `next_start`.
static void start_window(Reader *r) {
	r->page_count = 0;
	r->next_start = layout_first_page();
	r->laid = false;
}

// Remembers the pages of this window. When the last window of a chapter is reached and all the windows
// before it have been seen, the chapter is known whole.
static void note_window_pages(Reader *r) {
	if (!r->chapter_pages) return;
	if (r->windows_chapter != r->chapter) {
		memset(r->window_pages, 0, sizeof r->window_pages);
		r->windows_chapter = r->chapter;
	}
	if (r->text.window < READER_WINDOWS_MAX) r->window_pages[r->text.window] = (uint16_t)r->page_count;
	if (!ct_has_next(&r->text) && r->text.window < READER_WINDOWS_MAX) {
		uint32_t sum = 0;
		bool all = true;
		for (int w = 0; w <= r->text.window; w++) {
			if (r->window_pages[w] == 0) all = false;
			sum += r->window_pages[w];
		}
		if (all) {
			uint16_t n = sum >= READER_NO_TEXT ? READER_NO_TEXT - 1 : (uint16_t)sum;
			if (r->chapter_pages[r->chapter] != n) r->pages_changed = true;
			r->chapter_pages[r->chapter] = n;
		}
	}
}

// Lays out the pages of the text read so far, as far as they are final.
static void paginate_more(Reader *r) {
	while (r->page_count < READER_PAGES_MAX) {
		layout_page(r->text.buf, r->text.len, r->next_start, r->cols, r->rows, &r->style, &scratch);
		if (scratch.at_end && r->text.window_open) return; // the end of what is read, not of the window: wait
		r->start[r->page_count++] = r->next_start;
		if (scratch.at_end) break;
		r->next_start = scratch.next;
	}
	ct_complete(&r->text); // (a window with 1024 pages is not laid out further)
	r->laid = true;
	note_window_pages(r);
}

// Reads and lays out the rest of the window.
static void complete(Reader *r) {
	if (r->laid) return;
	ct_complete(&r->text);
	paginate_more(r);
}

// Lays out the whole current window to find where every page starts.
static void paginate(Reader *r) {
	start_window(r);
	complete(r);
}

// Makes sure page `page` of the window is laid out, if there is one: reads on in small pieces until it is.
static void ensure_page(Reader *r, int page) {
	while (page >= r->page_count && !r->laid) {
		ct_fill_more(&r->text, READER_STEP_BYTES);
		paginate_more(r);
	}
}

bool reader_finish_step(Reader *r) {
	if (!r->open || r->laid) return false;
	ct_fill_more(&r->text, READER_IDLE_BYTES);
	paginate_more(r);
	return true;
}

static int last_view_start(const Reader *r) {
	return (r->page_count - 1) / r->per_view * r->per_view;
}

// The page of the current window that holds `offset` (an offset within the window).
static int page_for(const Reader *r, uint32_t offset) {
	int p = 0;
	for (int i = 0; i < r->page_count; i++) {
		if (r->start[i].offset <= offset) p = i;
		else break;
	}
	return p;
}

static void layout_view(Reader *r) {
	r->view_count = 0;
	for (int i = 0; i < r->per_view; i++) {
		int p = r->page + i;
		if (p >= r->page_count) break;
		layout_page(r->text.buf, r->text.len, r->start[p], r->cols, r->rows, &r->style, &r->view[i]);
		r->view_count++;
	}
	r->redraw = true;
}

static void show_page(Reader *r, int page) {
	r->notice[0] = '\0';
	r->page = page / r->per_view * r->per_view;
	ensure_page(r, r->page + r->per_view - 1); // the pages of the view are laid out
	layout_view(r);
}

static int count_window(const Reader *r, const ChapterText *ct);

// A window passed on the way to the place wanted in a chapter: its pages are counted, so that the number of the page
// in the book is exact (a place in the second window of a long chapter would otherwise get an estimate, decision 111).
static void count_skipped(const ChapterText *ct, void *user) {
	Reader *r = user;
	if (!r->chapter_pages) return;
	if (r->windows_chapter != ct->chapter) {
		memset(r->window_pages, 0, sizeof r->window_pages);
		r->windows_chapter = ct->chapter;
	}
	if (ct->window < READER_WINDOWS_MAX) r->window_pages[ct->window] = (uint16_t)count_window(r, ct);
}

// Loads a chapter and shows the page holding `offset` (a chapter offset). Only the text up to that page is read and
// laid out; the rest of its window follows later (reader_finish_step) or when a page asks for it (decision 111).
static bool load_chapter(Reader *r, int chapter, uint32_t offset) {
	if (r->open) ct_close(&r->text);
	r->open = false;
	if (!ct_open_lazy(&r->text, &r->book, chapter, offset, count_skipped, r)) return false;
	r->open = true;
	r->chapter = chapter;
	start_window(r);

	uint32_t in_window = offset > r->text.base ? offset - r->text.base : 0;
	for (;;) {
		paginate_more(r);
		if (r->laid || r->next_start.offset > in_window) break; // the page that holds the offset is laid out
		ct_fill_more(&r->text, READER_STEP_BYTES);
	}
	show_page(r, page_for(r, in_window));
	return true;
}

// Whether a chapter has text. The answer is kept for the page numbers: a chapter without text counts no pages.
static bool has_text(Reader *r, int c) {
	if (r->chapter_pages) {
		if (r->chapter_pages[c] == READER_NO_TEXT) return false;
		if (r->chapter_pages[c] != 0) return true;
	}
	bool text = epub_chapter_has_text(&r->book, c);
	if (!text && r->chapter_pages) {
		r->chapter_pages[c] = READER_NO_TEXT;
		r->pages_changed = true;
	}
	return text;
}

// Whether it is known if a chapter has text, without reading any of it.
static bool text_known(const Reader *r, int c) { return r->chapter_pages && r->chapter_pages[c] != 0; }

// Loads a chapter whose text is not known (text_known) like load_chapter, and tells from what was read whether it has
// text, as has_text would: 1 if it has, 0 if not (it is loaded all the same, unless it could not be), -1 if it has but
// could not be loaded. The start of the chapter is then read once, not once to look for text and again to show it
// (decision 120). Only when the part read does not tell (a long chapter whose first part has no word and no picture)
// is it looked through by has_text.
static int load_text_chapter(Reader *r, int c, uint32_t offset) {
	if (!load_chapter(r, c, offset)) return has_text(r, c) ? -1 : 0; // (a chapter that cannot be opened has no text)
	const ChapterText *t = &r->text;
	// A word or a picture that gets a page was read (the picture is one has_text counts: fill_to keeps only those).
	if (t->has_words || t->image_count > 0) return 1;
	// The whole chapter is in this one window and it was all read: neither is in it. (Its page count, an empty page,
	// may have been noted while it was laid out: having no text is what is kept, as has_text would have.)
	if (t->window == 0 && !t->window_open && !ct_has_next(t)) {
		if (r->chapter_pages[c] != READER_NO_TEXT) r->pages_changed = true;
		r->chapter_pages[c] = READER_NO_TEXT;
		return 0;
	}
	return has_text(r, c);
}

// The next chapter, in the given direction, that has any text. -1 if none.
static int find_chapter(Reader *r, int from, int step) {
	for (int c = from + step; c >= 0 && c < r->book.chapter_count; c += step) {
		if (has_text(r, c)) return c;
	}
	return -1;
}

EpubResult reader_open(Reader *r, const char *path, int chapter, uint32_t offset, int cols, int rows,
                       int per_view, const LayoutStyle *style) {
	return reader_open_saved(r, path, chapter, offset, cols, rows, per_view, style, NULL, NULL);
}

EpubResult reader_open_saved(Reader *r, const char *path, int chapter, uint32_t offset, int cols, int rows,
                             int per_view, const LayoutStyle *style, ReaderSavedPagesFn saved, void *user) {
	memset(r, 0, sizeof *r);
	LayoutStyle fallback = LAYOUT_STYLE_DEFAULT;
	r->style = style ? *style : fallback;
	r->cols = cols;
	r->rows = rows;
	r->per_view = per_view < 1 ? 1 : (per_view > READER_VIEW_MAX ? READER_VIEW_MAX : per_view);

	EpubResult result = epub_open(&r->book, path);
	if (result != EPUB_OK) return result;
	// Hyphenation uses English patterns: only for a book in English (decision 093).
	if ((r->style.scripts & SCRIPT_HYPHEN) && strncmp(r->book.lang, "en", 2) != 0) r->style.scripts &= (uint8_t)~SCRIPT_HYPHEN;

	r->chapter_start = malloc(sizeof *r->chapter_start * ((size_t)r->book.chapter_count + 1));
	if (!r->chapter_start) {
		epub_close(&r->book);
		return EPUB_ERR_MEMORY;
	}
	for (int i = 0; i < r->book.chapter_count; i++) {
		r->chapter_start[i] = r->total_bytes;
		r->total_bytes += r->book.chapter_size[i];
	}
	r->chapter_start[r->book.chapter_count] = r->total_bytes;
	r->windows_chapter = -1;
	r->chapter_pages = calloc((size_t)r->book.chapter_count + 1, sizeof *r->chapter_pages);
	if (!r->chapter_pages) {
		free(r->chapter_start);
		r->chapter_start = NULL;
		epub_close(&r->book);
		return EPUB_ERR_MEMORY;
	}

	if (saved) saved(r, user); // the chapters without text are known from them

	if (chapter < 0 || chapter >= r->book.chapter_count) {
		chapter = 0;
		offset = 0;
	}
	// The chapter to show and the first chapter with text, which are the same chapters as when each chapter that
	// matters was looked at before any was loaded (decision 120): a chapter about to be shown is loaded and looked at
	// in one go (load_text_chapter). `loaded` is the chapter that is loaded so far, -1 for none.
	int loaded = -1;
	int text0;
	if (chapter == 0 && !text_known(r, 0)) {
		text0 = load_text_chapter(r, 0, offset);
		if (text0 < 0) goto failed;
		if (r->open) loaded = 0;
	} else {
		text0 = has_text(r, 0);
	}
	// A chapter with nothing to read (a cover picture) at the start is not counted.
	r->first_chapter = text0 ? 0 : find_chapter(r, 0, 1);
	if (r->first_chapter < 0) r->first_chapter = 0;
	if (offset == 0 && chapter < r->first_chapter) chapter = r->first_chapter;
	if (offset == 0 && chapter != r->first_chapter && chapter != loaded) {
		int text;
		if (text_known(r, chapter)) {
			text = has_text(r, chapter);
		} else {
			text = load_text_chapter(r, chapter, 0);
			if (text < 0) goto failed;
			if (r->open) loaded = chapter;
		}
		if (!text) {
			int next = find_chapter(r, chapter, 1);
			if (next >= 0) chapter = next;
		}
	}
	if (chapter != loaded && !load_chapter(r, chapter, offset)) goto failed;
	return EPUB_OK;

failed:
	reader_close(r);
	return EPUB_ERR_READ;
}

void reader_close(Reader *r) {
	counter_close();
	picture_cache_clear();
	if (r->open) ct_close(&r->text);
	r->open = false;
	free(r->chapter_start);
	r->chapter_start = NULL;
	free(r->chapter_pages);
	r->chapter_pages = NULL;
	if (r->book.chapter) epub_close(&r->book);
}

bool reader_next(Reader *r) {
	if (!r->open) return false;

	ensure_page(r, r->page + r->per_view); // is there a page after this view?
	if (r->page + r->per_view < r->page_count) {
		show_page(r, r->page + r->per_view);
		return true;
	}
	if (ct_has_next(&r->text)) { // (the window is laid out whole here)
		ct_next_window_lazy(&r->text, CT_FIRST_SLACK);
		start_window(r);
		show_page(r, 0);
		return true;
	}
	int next = find_chapter(r, r->chapter, 1);
	if (next < 0) return false;
	return load_chapter(r, next, 0);
}

bool reader_prev(Reader *r) {
	if (!r->open) return false;

	if (r->page > 0) {
		show_page(r, r->page - r->per_view);
		return true;
	}
	if (r->text.window > 0) {
		if (!ct_prev_window(&r->text)) return false;
		paginate(r);
		show_page(r, last_view_start(r));
		return true;
	}
	int prev = find_chapter(r, r->chapter, -1);
	if (prev < 0) return false;
	if (!load_chapter(r, prev, 0xFFFFFFFFu)) return false; // the last window of that chapter
	show_page(r, last_view_start(r));
	return true;
}

int reader_chapter(const Reader *r) { return r->chapter; }

int reader_chapter_number(const Reader *r) {
	int n = r->chapter - r->first_chapter + 1;
	return n < 1 ? 1 : n;
}

int reader_chapter_total(const Reader *r) {
	int n = r->book.chapter_count - r->first_chapter;
	return n < 1 ? 1 : n;
}

void reader_set_style(Reader *r, LayoutStyle style) {
	if (!r->open) return;
	uint32_t keep = reader_offset(r);
	r->style = style;
	forget_pages(r);
	paginate(r);
	uint32_t in_window = keep > r->text.base ? keep - r->text.base : 0;
	show_page(r, page_for(r, in_window));
}

uint32_t reader_offset(const Reader *r) {
	if (!r->open || r->page >= r->page_count) return 0;
	return r->text.base + r->start[r->page].offset;
}

void reader_resize(Reader *r, int cols, int rows, int per_view) {
	if (!r->open) return;
	uint32_t keep = reader_offset(r);
	r->cols = cols;
	r->rows = rows;
	r->per_view = per_view < 1 ? 1 : (per_view > READER_VIEW_MAX ? READER_VIEW_MAX : per_view);
	forget_pages(r); // a new page size makes other pages
	paginate(r);
	uint32_t in_window = keep > r->text.base ? keep - r->text.base : 0;
	show_page(r, page_for(r, in_window));
}

void reader_footer_text(char *out, size_t cap, FooterInfo info, const char *page, const char *percent) {
	bool show_page = page && (info == FOOTER_BOTH || info == FOOTER_PAGE);
	bool show_percent = percent && (info == FOOTER_BOTH || info == FOOTER_PERCENT);
	snprintf(out, cap, "%s%s%s", show_page ? page : "", show_page && show_percent ? " " : "", show_percent ? percent : "");
}

int reader_percent(const Reader *r) {
	if (!r->open || r->total_bytes == 0) return 0;

	// How far through this chapter: the position in the text, scaled by how much
	// of the chapter file the text read so far stands for.
	uint64_t text_end = (uint64_t)r->text.base + r->text.len;
	uint64_t here = (uint64_t)r->text.base + (r->page < r->page_count ? r->start[r->page].offset : 0);
	uint64_t permille = text_end ? here * (uint64_t)ct_progress(&r->text) / text_end : 0; // 0..1000

	uint64_t size = r->book.chapter_size[r->chapter];
	uint64_t done = r->chapter_start[r->chapter] + size * permille / 1000;
	int percent = (int)(done * 100 / r->total_bytes);
	return percent > 100 ? 100 : percent;
}

int reader_page_number(const Reader *r, int slot) { return r->page + slot + 1; }
int reader_page_total(const Reader *r) { return r->page_count; }

// Pages per byte of chapter file, as a fraction pages / bytes. It comes from the chapters that are
// known, mixed with a first guess: in the three test books a page took about one byte of chapter
// file for each cell of the page (columns times rows), at every page size, so that guess counts as
// if READER_PRIOR_BYTES of file had been seen. Real chapters outweigh it as they are laid out.
#define READER_PRIOR_BYTES (128 * 1024)

static void page_density(const Reader *r, uint64_t *pages, uint64_t *bytes) {
	uint64_t cells = (uint64_t)(r->cols > 0 ? r->cols : 1) * (uint64_t)(r->rows > 0 ? r->rows : 1);
	uint64_t p = 0, b = 0;
	for (int i = 0; i < r->book.chapter_count; i++) {
		if (r->chapter_pages[i] && r->chapter_pages[i] != READER_NO_TEXT) {
			p += r->chapter_pages[i];
			b += r->book.chapter_size[i];
		}
	}
	// pages = p + prior / cells and bytes = b + prior, both multiplied by `cells` to stay in integers.
	*pages = p * cells + READER_PRIOR_BYTES;
	*bytes = (b + READER_PRIOR_BYTES) * cells;
}

// The pages before the current chapter and in the whole book.
static void book_counts(const Reader *r, uint64_t *before, uint64_t *total) {
	uint64_t p, b;
	page_density(r, &p, &b);
	uint64_t known_before = 0, known_total = 0, bytes_before = 0, bytes_total = 0;
	for (int i = 0; i < r->book.chapter_count; i++) {
		uint16_t n = r->chapter_pages[i];
		if (n == READER_NO_TEXT) continue; // no pages at all
		if (n) {
			known_total += n;
			if (i < r->chapter) known_before += n;
		} else {
			bytes_total += r->book.chapter_size[i];
			if (i < r->chapter) bytes_before += r->book.chapter_size[i];
		}
	}
	*before = known_before + (b ? bytes_before * p / b : 0);
	*total = known_total + (b ? bytes_total * p / b : 0);
}

// Pages of the chapter in the windows before the current one: exact when they were all seen,
// otherwise the windows are taken to be as long as this one.
static uint64_t pages_before_window(const Reader *r) {
	// The pages of this window while it is not laid out whole: what the part laid out so far suggests for a full window.
	uint64_t window_pages = (uint64_t)r->page_count;
	if (!r->laid && r->next_start.offset > 0) window_pages = window_pages * CT_SOFT_LIMIT / r->next_start.offset;
	if (r->windows_chapter != r->chapter) return (uint64_t)r->text.window * window_pages;
	uint64_t sum = 0;
	for (int w = 0; w < r->text.window; w++) {
		if (w >= READER_WINDOWS_MAX || r->window_pages[w] == 0) return (uint64_t)r->text.window * window_pages;
		sum += r->window_pages[w];
	}
	return sum;
}

int reader_book_page(const Reader *r, int slot) {
	if (!r->open || !r->chapter_pages) return 1;
	uint64_t before, total;
	book_counts(r, &before, &total);
	uint64_t in_chapter = pages_before_window(r) + (uint64_t)(r->page + slot + 1);
	uint64_t n = before + in_chapter;
	return n > 0x7FFFFFFF ? 0x7FFFFFFF : (int)n;
}

int reader_book_pages(const Reader *r) {
	if (!r->open || !r->chapter_pages) return 1;
	uint64_t before, total;
	book_counts(r, &before, &total);
	int here = reader_book_page(r, r->view_count > 0 ? r->view_count - 1 : 0);
	return total < (uint64_t)here ? here : (total > 0x7FFFFFFF ? 0x7FFFFFFF : (int)total);
}

// ---- Position, bookmarks and notices ----

bool reader_goto(Reader *r, int chapter, uint32_t offset) {
	if (!r->open || chapter < 0 || chapter >= r->book.chapter_count) return false;

	complete(r); // the whole window must be known to tell whether the place is in it
	uint32_t base = r->text.base;
	// An offset at the very end of the window is the start of the next one, if there is a next one.
	bool inside = offset >= base && (offset < base + r->text.len || (offset == base + r->text.len && !ct_has_next(&r->text)));
	if (chapter == r->chapter && inside) {
		show_page(r, page_for(r, offset - base)); // already loaded
		return true;
	}
	return load_chapter(r, chapter, offset);
}

void reader_page_range(const Reader *r, int slot, uint32_t *from, uint32_t *to) {
	if (!r->open || slot < 0 || slot >= r->view_count) {
		*from = *to = 0;
		return;
	}
	*from = r->text.base + r->view[slot].start.offset;
	*to = r->text.base + r->view[slot].next.offset;
}

bool reader_page_marked(const Reader *r, int slot, const BookMarks *marks) {
	uint32_t from, to;
	reader_page_range(r, slot, &from, &to);
	return marks_count_range(marks, r->chapter, from, to) > 0;
}

int reader_next_pictures(Reader *r, const CtImage **out, int max) {
	if (!r->open || r->view_count == 0 || max <= 0) return 0;
	int n = 0;
	uint32_t after = r->view[r->view_count - 1].next.offset; // where the page after the ones shown starts, in the window
	for (int i = 0; i < r->text.image_count && n < max; i++) {
		if (r->text.images[i].offset >= after) out[n++] = &r->text.images[i]; // (they are in the order of the text)
	}
	// The rest of the chapter is in memory (laid out, and no window follows): the pictures after it are those the
	// following chapters start with (a chapter heading that is drawn, a plate that is a file of its own). They are
	// named from any page of the chapter, not only its last (decision 121): a few pages read quickly, such as a list of
	// contents, then leave the time to decode them.
	if (n == max || !r->laid || ct_has_next(&r->text)) return n;
	if (r->lead_for != r->chapter + 1) {
		r->lead_for = r->chapter + 1;
		r->lead_found = r->lead2_found = false;
		int next = find_chapter(r, r->chapter, 1);
		bool alone = false;
		if (next >= 0) {
			memset(&r->lead, 0, sizeof r->lead);
			r->lead_found = epub_chapter_lead_image(&r->book, next, r->lead.path, sizeof r->lead.path, &r->lead.info, &alone);
		}
		// A chapter that is only a picture is gone through quickly: the picture after it is looked for too.
		int after_next = r->lead_found && alone ? find_chapter(r, next, 1) : -1;
		if (after_next >= 0) {
			memset(&r->lead2, 0, sizeof r->lead2);
			r->lead2_found = epub_chapter_lead_image(&r->book, after_next, r->lead2.path, sizeof r->lead2.path, &r->lead2.info, NULL);
		}
	}
	if (r->lead_found && n < max) out[n++] = &r->lead;
	if (r->lead_found && r->lead2_found && n < max) out[n++] = &r->lead2;
	return n;
}

const CtImage *reader_next_picture(Reader *r) {
	const CtImage *next;
	return reader_next_pictures(r, &next, 1) == 1 ? next : NULL;
}

void reader_set_notice(Reader *r, const char *text) {
	snprintf(r->notice, sizeof r->notice, "%s", text);
	r->redraw = true;
}

void reader_snippet(const Reader *r, int slot, char *out, size_t cap) {
	size_t n = 0;
	if (cap == 0) return;
	out[0] = '\0';
	if (!r->open || slot < 0 || slot >= r->view_count) return;

	const Page *page = &r->view[slot];
	if (page->picture) {
		snprintf(out, cap, "[picture]");
		return;
	}
	bool space = false;
	for (int l = 0; l < page->line_count && n + 4 < cap; l++) {
		if (n > 0) space = true; // a new line is a space between words
		for (int k = 0; k < page->line[l].len && n + 5 < cap; k++) {
			Glyph g = page->line[l].glyph[k];
			if (g == GLYPH_FILL) continue;
			if (g == ' ' || g < 0x20) {
				space = n > 0;
				continue;
			}
			if (space) out[n++] = ' ';
			space = false;
			// A glyph is a Latin-1 character or a code point (text.h): write it out as UTF-8.
			if (g < 0x80) {
				out[n++] = (char)g;
			} else if (g < 0x800) {
				out[n++] = (char)(0xC0 | (g >> 6));
				out[n++] = (char)(0x80 | (g & 0x3F));
			} else {
				out[n++] = (char)(0xE0 | (g >> 12));
				out[n++] = (char)(0x80 | ((g >> 6) & 0x3F));
				out[n++] = (char)(0x80 | (g & 0x3F));
			}
		}
		if (n >= 24) break; // enough to recognise the page
	}
	out[n] = '\0';
}

ToggleResult reader_toggle_bookmark(Reader *r, BookMarks *marks) {
	int removed = 0;
	for (int slot = 0; slot < r->view_count; slot++) {
		uint32_t from, to;
		reader_page_range(r, slot, &from, &to);
		removed += marks_remove_range(marks, r->chapter, from, to);
	}
	if (removed > 0) {
		reader_set_notice(r, "Bookmark removed");
		return TOGGLE_REMOVED;
	}

	uint32_t from, to;
	reader_page_range(r, 0, &from, &to);
	char text[MARK_TEXT_MAX * 2];
	reader_snippet(r, 0, text, sizeof text);

	if (marks_add(marks, r->chapter, from, text) == MARK_FULL) {
		reader_set_notice(r, "Bookmarks full");
		return TOGGLE_FULL;
	}
	reader_set_notice(r, "Bookmark added");
	return TOGGLE_ADDED;
}

static void copy_cut(char *dst, size_t cap, const char *src, int max) {
	size_t n = src ? strlen(src) : 0;
	if ((int)n > max) n = (size_t)(max < 0 ? 0 : max);
	if (n >= cap) n = cap - 1;
	if (src && n > 0) memcpy(dst, src, n);
	dst[n] = '\0';
}

void reader_status_fit(const char *left, const char *right, int cols, bool prefer_left, char *out_left,
                       char *out_right, size_t cap) {
	int ln = left ? (int)strlen(left) : 0, rn = right ? (int)strlen(right) : 0;

	if (ln + 1 + rn <= cols || ln == 0 || rn == 0) {
		copy_cut(out_left, cap, left, cols);
		copy_cut(out_right, cap, right, cols - (ln > 0 ? ln + 1 : 0));
		return;
	}
	if (prefer_left) {
		copy_cut(out_left, cap, left, cols);
		out_right[0] = '\0';
	} else {
		out_left[0] = '\0';
		copy_cut(out_right, cap, right, cols);
	}
}

bool reader_book_pages_exact(const Reader *r) {
	if (!r->open || !r->chapter_pages) return false;
	for (int i = 0; i < r->book.chapter_count; i++) {
		if (r->chapter_pages[i] == 0) return false;
	}
	return true;
}

// ---- Counting the rest of the book ----

// The pages of a window of text, laid out like paginate does.
static int count_window(const Reader *r, const ChapterText *ct) {
	PageStart s = layout_first_page();
	int n = 0;
	while (n < READER_PAGES_MAX) {
		n++;
		layout_page(ct->buf, ct->len, s, r->cols, r->rows, &r->style, &scratch);
		if (scratch.at_end) break;
		s = scratch.next;
	}
	return n;
}

// The window of the counter that is being read and counted in small steps (decision 113).
static PageStart counter_next;
static int counter_win_pages;
static bool counter_laid;
static bool counter_has_text; // a window of the chapter had words or a picture that gets a page

static void counter_start_window(void) {
	counter_next = layout_first_page();
	counter_win_pages = 0;
	counter_laid = false;
}

// Counts the pages of the text read so far that are final (as paginate_more does).
static void counter_count_more(const Reader *r) {
	while (counter_win_pages < READER_PAGES_MAX) {
		layout_page(counter.buf, counter.len, counter_next, r->cols, r->rows, &r->style, &scratch);
		if (scratch.at_end && counter.window_open) return; // the end of what is read, not of the window
		counter_win_pages++;
		if (scratch.at_end) break;
		counter_next = scratch.next;
	}
	ct_complete(&counter);
	counter_laid = true;
}

// The chapter to count next: the first unknown one before the current chapter, else the first after it.
static int next_unknown(const Reader *r) {
	for (int i = 0; i < r->book.chapter_count; i++) {
		if (r->chapter_pages[i] == 0 && i < r->chapter) return i;
	}
	for (int i = r->chapter + 1; i < r->book.chapter_count; i++) {
		if (r->chapter_pages[i] == 0) return i;
	}
	// The current chapter itself when it is a long one that has not been seen whole.
	return r->chapter_pages[r->chapter] == 0 ? r->chapter : -1;
}

// One small step of counting (decision 055, in smaller pieces by decision 113): open a chapter, or read a few KB of its
// window and count the pages that are final, or go on to the next window, or finish the chapter.
bool reader_count_step(Reader *r) {
	if (!r->open || !r->chapter_pages) return false;

	if (!counter_open) {
		int c = next_unknown(r);
		if (c < 0) return false;
		// Not has_text first: it read the start of the chapter, which the counter then read again (decision 120). The
		// counter finds out the same thing: a chapter without words or pictures counts no pages.
		if (!ct_open_start(&counter, &r->book, c)) {
			r->chapter_pages[c] = READER_NO_TEXT; // it cannot be read, so it counts no pages (and is not tried again)
			r->pages_changed = true;
			return true;
		}
		counter_open = true;
		counter_chapter = c;
		counter_sum = 0;
		counter_has_text = false;
		counter_start_window();
		return true;
	}

	ct_fill_more(&counter, READER_IDLE_BYTES);
	counter_count_more(r);
	if (counter.has_words || counter.image_count > 0) counter_has_text = true;
	if (!counter_laid) return true;

	counter_sum += (uint32_t)counter_win_pages;
	if (!ct_has_next(&counter)) {
		uint16_t n = counter_sum >= READER_NO_TEXT ? READER_NO_TEXT - 1 : (uint16_t)counter_sum;
		if (n == 0) n = 1;
		r->chapter_pages[counter_chapter] = counter_has_text ? n : READER_NO_TEXT;
		r->pages_changed = true;
		counter_close();
	} else if (!ct_next_window_lazy(&counter, 0)) {
		counter_close(); // it could not go on: start this chapter again next time
	} else {
		counter_start_window();
	}
	return true;
}

bool reader_at_end(Reader *r) {
	if (!r->open || r->page_count == 0) return false;
	if (r->page + r->per_view < r->page_count) return false;     // more pages in this window
	// A window that is not read whole yet is not the last one when another chapter with text follows, so it is
	// not read for this (decision 111).
	if (!r->laid && find_chapter(r, r->chapter, 1) >= 0) return false;
	complete(r);
	if (r->page + r->per_view < r->page_count || ct_has_next(&r->text)) return false;
	return find_chapter(r, r->chapter, 1) < 0;                   // and no later chapter with anything in it
}

bool reader_pages_of(Reader *r, int chapter, const uint32_t *offsets, int n, int *out) {
	for (int i = 0; i < n; i++) out[i] = 0;
	if (n <= 0 || !r->open || !reader_book_pages_exact(r) || chapter < 0 || chapter >= r->book.chapter_count) return false;
	uint32_t before = 0;
	for (int i = 0; i < chapter; i++) before += r->chapter_pages[i] == READER_NO_TEXT ? 0 : r->chapter_pages[i];
	if (r->chapter_pages[chapter] == READER_NO_TEXT) return false;

	// Places at the very start of the chapter are on its first page, which needs no laying out.
	int pending = 0;
	for (int i = 0; i < n; i++) {
		if (offsets[i] == 0) out[i] = (int)before + 1;
		else pending++;
	}
	if (pending == 0) return true;

	ChapterText *tmp = malloc(sizeof *tmp);
	if (!tmp) return false;
	memset(tmp, 0, sizeof *tmp);
	if (!ct_open(tmp, &r->book, chapter, 0)) {
		free(tmp);
		return false;
	}
	for (;;) {
		// Lay the window out page by page. A place belongs to the first page that ends after it; the last window takes
		// everything that is left.
		bool last_window = !ct_has_next(tmp);
		PageStart s = layout_first_page();
		int k = 0;
		for (;;) {
			layout_page(tmp->buf, tmp->len, s, r->cols, r->rows, &r->style, &scratch);
			bool last = scratch.at_end;
			uint32_t page_end = tmp->base + scratch.next.offset;
			for (int i = 0; i < n; i++) {
				if (out[i] != 0) continue;
				if (offsets[i] < page_end || (last && last_window)) {
					out[i] = (int)before + k + 1;
					pending--;
				}
			}
			if (pending == 0 || last || k + 1 >= READER_PAGES_MAX) break;
			s = scratch.next;
			k++;
		}
		if (pending == 0 || last_window) break;
		before += (uint32_t)(k + 1);
		if (!ct_next_window(tmp)) break;
	}
	ct_close(tmp);
	free(tmp);
	return true;
}

int reader_page_of(Reader *r, int chapter, uint32_t offset) {
	int page = 0;
	reader_pages_of(r, chapter, &offset, 1, &page);
	return page;
}

bool reader_goto_book_page(Reader *r, int page) {
	if (!r->open || !reader_book_pages_exact(r)) return false;

	uint64_t total = 0;
	for (int i = 0; i < r->book.chapter_count; i++) total += r->chapter_pages[i] == READER_NO_TEXT ? 0 : r->chapter_pages[i];
	if (total == 0) return false;
	if (page < 1) page = 1;
	if ((uint64_t)page > total) page = (int)total;

	// The chapter that holds the page, and the page's place in it.
	uint64_t before = 0;
	int chapter = -1;
	for (int i = 0; i < r->book.chapter_count; i++) {
		if (r->chapter_pages[i] == READER_NO_TEXT) continue;
		if ((uint64_t)(page - 1) < before + r->chapter_pages[i]) {
			chapter = i;
			break;
		}
		before += r->chapter_pages[i];
	}
	if (chapter < 0) return false;
	int k = (int)((uint64_t)(page - 1) - before);

	if (!load_chapter(r, chapter, 0)) return false;
	complete(r);
	// A long chapter is several windows: skip the ones before the page.
	while (k >= r->page_count && ct_has_next(&r->text)) {
		k -= r->page_count;
		ct_next_window(&r->text);
		paginate(r);
	}
	show_page(r, k < r->page_count ? k : r->page_count - 1);
	return true;
}

int reader_export_pages(const Reader *r, uint16_t *out, int cap) {
	if (!r->open || !r->chapter_pages || cap < r->book.chapter_count) return 0;
	int known = 0;
	for (int i = 0; i < r->book.chapter_count; i++) {
		out[i] = r->chapter_pages[i];
		known += out[i] != 0;
	}
	return known > 0 ? r->book.chapter_count : 0;
}

int reader_import_pages(Reader *r, const uint16_t *pages, int count) {
	if (!r->chapter_pages || count != r->book.chapter_count) return 0; // (also while the book is being opened)
	int taken = 0;
	for (int i = 0; i < count; i++) {
		if (r->chapter_pages[i] == 0 && pages[i] != 0) {
			r->chapter_pages[i] = pages[i];
			taken++;
		}
	}
	return taken;
}
