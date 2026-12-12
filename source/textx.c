#include "textx.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

// What a tag name is, worked out once for each tag (decision 120): the bits below, and for a block its kind and
// heading level. It was some 35 case-insensitive comparisons with the lists of names for every tag, about a tenth of
// the time of counting the pages of a book on the DS.
#define TAG_VOID  0x01  // never has contents: area, base, br, col, embed, hr, img, input, link, meta, param, source, ...
#define TAG_SKIP  0x02  // contents are left out, and the element is a break in the text: head, style, script, svg, ...
#define TAG_BLOCK 0x04  // starts a block of the kind in TAG_KIND
#define TAG_BR    0x08
#define TAG_IMG   0x10
#define TAG_HR    0x20
#define TAG_CELL  0x40  // td, th
#define TAG_IMAGE 0x80  // <image>, the picture inside an SVG
#define TAG_KIND(info) ((BlockKind)(((info) >> 8) & 15))
#define TAG_LEVEL(info) ((int)(((info) >> 12) & 15))
#define BLK(kind, level) (TAG_BLOCK | ((kind) << 8) | ((level) << 12))

typedef struct {
	const char *name; // lower case
	uint16_t info;
} TagName;

// Sorted by the first letter (tag_info looks from the first entry with the name's first letter).
static const TagName tag_names[] = {
	{ "address", BLK(BLOCK_PARAGRAPH, 0) }, { "area", TAG_VOID }, { "article", BLK(BLOCK_PARAGRAPH, 0) },
	{ "aside", BLK(BLOCK_PARAGRAPH, 0) },
	{ "base", TAG_VOID }, { "blockquote", BLK(BLOCK_QUOTE, 0) }, { "body", BLK(BLOCK_PARAGRAPH, 0) },
	{ "br", TAG_VOID | TAG_BR },
	{ "caption", BLK(BLOCK_PARAGRAPH, 0) }, { "center", BLK(BLOCK_PARAGRAPH, 0) }, { "col", TAG_VOID },
	{ "command", TAG_VOID },
	{ "dd", BLK(BLOCK_PARAGRAPH, 0) }, { "details", BLK(BLOCK_PARAGRAPH, 0) }, { "div", BLK(BLOCK_PARAGRAPH, 0) },
	{ "dl", BLK(BLOCK_PARAGRAPH, 0) }, { "dt", BLK(BLOCK_PARAGRAPH, 0) },
	{ "embed", TAG_VOID },
	{ "fieldset", BLK(BLOCK_PARAGRAPH, 0) }, { "figcaption", BLK(BLOCK_PARAGRAPH, 0) },
	{ "figure", BLK(BLOCK_PARAGRAPH, 0) }, { "footer", BLK(BLOCK_PARAGRAPH, 0) }, { "form", BLK(BLOCK_PARAGRAPH, 0) },
	{ "h1", BLK(BLOCK_HEADING, 1) }, { "h2", BLK(BLOCK_HEADING, 2) }, { "h3", BLK(BLOCK_HEADING, 3) },
	{ "h4", BLK(BLOCK_HEADING, 4) }, { "h5", BLK(BLOCK_HEADING, 5) }, { "h6", BLK(BLOCK_HEADING, 6) },
	{ "head", TAG_SKIP }, { "header", BLK(BLOCK_PARAGRAPH, 0) }, { "hr", TAG_VOID | TAG_HR },
	{ "image", TAG_IMAGE }, { "img", TAG_VOID | TAG_IMG }, { "input", TAG_VOID },
	{ "keygen", TAG_VOID },
	{ "li", BLK(BLOCK_LIST_ITEM, 0) }, { "link", TAG_VOID },
	{ "main", BLK(BLOCK_PARAGRAPH, 0) }, { "math", TAG_SKIP }, { "meta", TAG_VOID },
	{ "nav", BLK(BLOCK_PARAGRAPH, 0) }, { "noscript", TAG_SKIP },
	{ "ol", BLK(BLOCK_PARAGRAPH, 0) },
	{ "p", BLK(BLOCK_PARAGRAPH, 0) }, { "param", TAG_VOID }, { "pre", BLK(BLOCK_PARAGRAPH, 0) },
	{ "script", TAG_SKIP }, { "section", BLK(BLOCK_PARAGRAPH, 0) }, { "source", TAG_VOID }, { "style", TAG_SKIP },
	{ "summary", BLK(BLOCK_PARAGRAPH, 0) }, { "svg", TAG_SKIP },
	{ "table", BLK(BLOCK_PARAGRAPH, 0) }, { "tbody", BLK(BLOCK_PARAGRAPH, 0) }, { "td", TAG_CELL },
	{ "template", TAG_SKIP }, { "tfoot", BLK(BLOCK_PARAGRAPH, 0) }, { "th", TAG_CELL },
	{ "thead", BLK(BLOCK_PARAGRAPH, 0) }, { "title", TAG_SKIP }, { "tr", BLK(BLOCK_ROW, 0) }, { "track", TAG_VOID },
	{ "ul", BLK(BLOCK_PARAGRAPH, 0) },
	{ "wbr", TAG_VOID },
};
#define TAG_NAME_MAX 10 // the longest of them: blockquote, figcaption

// The first entry for each letter, made on first use.
static uint8_t tag_first[27];
static bool tag_first_ready;

// The TAG_ bits of a tag name, case ignored (ASCII letters only, as strcasecmp does in the C locale), 0 for any other.
static unsigned tag_info(const char *name) {
	if (!tag_first_ready) {
		int count = (int)(sizeof tag_names / sizeof tag_names[0]);
		for (int c = 0, i = 0; c < 26; c++) {
			while (i < count && tag_names[i].name[0] < 'a' + c) i++;
			tag_first[c] = (uint8_t)i;
		}
		tag_first[26] = (uint8_t)count;
		tag_first_ready = true;
	}
	char low[TAG_NAME_MAX + 1];
	int n = 0;
	for (; name[n]; n++) {
		if (n == TAG_NAME_MAX) return 0;
		char c = name[n];
		low[n] = (char)(c >= 'A' && c <= 'Z' ? c + 32 : c);
	}
	low[n] = '\0';
	if (n == 0 || low[0] < 'a' || low[0] > 'z') return 0;
	int letter = low[0] - 'a';
	for (int i = tag_first[letter]; i < tag_first[letter + 1]; i++) {
		const char *t = tag_names[i].name;
		int k = 1;
		while (t[k] && t[k] == low[k]) k++;
		if (t[k] == low[k]) return tag_names[i].info;
	}
	return 0;
}

static bool contains_word(const char *list, const char *word) {
	size_t n = strlen(word);
	for (const char *p = list; *p;) {
		while (*p == ' ') p++;
		if (strncasecmp(p, word, n) == 0 && (p[n] == ' ' || p[n] == '\0')) return true;
		while (*p && *p != ' ') p++;
	}
	return false;
}

void textx_init(TextExtractor *tx, XmlReadFn read, void *user) {
	memset(tx, 0, sizeof *tx);
	xml_init(&tx->xml, read, user);
	tx->need_block = true;
}

// Describes what kind of block a tag starts, if any, from its TAG_ bits. Returns false for inline tags.
static bool block_kind(unsigned info, BlockKind *kind, int *level) {
	*kind = TAG_KIND(info);
	*level = TAG_LEVEL(info);
	return (info & TAG_BLOCK) != 0;
}

static void push_block(TextExtractor *tx, const char *name, BlockKind kind, int level) {
	if (tx->stack_depth >= TEXTX_STACK) return;
	TextBlock *b = &tx->stack[tx->stack_depth++];
	size_t n = strlen(name); // block names are all short, so this never cuts one
	if (n >= sizeof b->name) n = sizeof b->name - 1;
	memcpy(b->name, name, n);
	b->name[n] = '\0';
	b->kind = kind;
	b->level = level;
}

// Closes the block with this name. A missing closing tag for something inside
// it is forgiven. A closing tag with no matching opening one is ignored.
static void pop_block(TextExtractor *tx, const char *name) {
	for (int i = tx->stack_depth - 1; i >= 0; i--) {
		if (strncasecmp(tx->stack[i].name, name, sizeof tx->stack[i].name - 1) == 0) {
			tx->stack_depth = i;
			return;
		}
	}
}

static void current_block(const TextExtractor *tx, BlockKind *kind, int *level) {
	// Walk down to the nearest heading, list item or quote, else a plain paragraph.
	*kind = BLOCK_PARAGRAPH;
	*level = 0;
	for (int i = tx->stack_depth - 1; i >= 0; i--) {
		if (tx->stack[i].kind != BLOCK_PARAGRAPH) {
			*kind = tx->stack[i].kind;
			*level = tx->stack[i].level;
			return;
		}
	}
}

static void put_word(TextExtractor *tx, TextItem *item) {
	item->kind = TEXT_WORD;
	// A word is a few bytes: a loop, not a call of memcpy for each word. The length is a local: a byte stored could
	// be any variable for the compiler, which then reads the length again for each byte (decision 120).
	int n = tx->word_len;
	const char *src = tx->word;
	char *dst = item->text;
	for (int i = 0; i < n; i++) dst[i] = src[i];
	dst[n] = '\0';
	item->text_len = n;
	item->space_before = tx->word_space;
	tx->word_len = 0;
}

static void put_block(TextExtractor *tx, TextItem *item) {
	item->kind = TEXT_BLOCK;
	current_block(tx, &item->block, &item->level);
	tx->need_block = false;
	tx->block_start = true;
}

// Length of the UTF-8 character starting with `lead`, at least 1.
static int char_len(unsigned char lead) {
	if (lead < 0x80) return 1;
	if ((lead & 0xE0) == 0xC0) return 2;
	if ((lead & 0xF0) == 0xE0) return 3;
	if ((lead & 0xF8) == 0xF0) return 4;
	return 1;
}

typedef enum { CH_WORD, CH_SPACE, CH_DROP } CharClass;

// Spaces separate words. A few invisible characters are dropped. Everything
// else, including the no-break space, belongs to a word.
static CharClass classify(const char *s, int len) {
	unsigned char c = (unsigned char)s[0];
	if (len == 1) return (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v') ? CH_SPACE : CH_WORD;
	if (len == 3 && c == 0xE2) {
		unsigned char b1 = (unsigned char)s[1], b2 = (unsigned char)s[2];
		if (b1 == 0x80 && (b2 >= 0x82 && b2 <= 0x8A)) return CH_SPACE;       // en, em, thin and other spaces
		if (b1 == 0x80 && (b2 == 0x8B || b2 == 0x8C || b2 == 0x8D)) return CH_DROP; // zero width
		if (b1 == 0x80 && b2 == 0xAF) return CH_SPACE;                        // narrow no-break space
		if (b1 == 0x81 && b2 == 0xA0) return CH_DROP;                         // word joiner
	}
	if (len == 3 && c == 0xE3 && (unsigned char)s[1] == 0x80 && (unsigned char)s[2] == 0x80) return CH_SPACE; // ideographic space
	if (len == 3 && c == 0xEF && (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF) return CH_DROP;  // byte order mark
	return CH_WORD;
}

// Scans the current text piece until a word is complete. Returns true with
// the word in `item`, or false when the piece is used up.
static bool scan_text(TextExtractor *tx, TextItem *item) {
	const char *text = tx->xml.text;
	size_t len = tx->xml.text_len;

	while (tx->scan < len) {
		int n = char_len((unsigned char)text[tx->scan]);
		if (tx->scan + (size_t)n > len) n = (int)(len - tx->scan); // cut-off character
		const char *ch = text + tx->scan;

		switch (classify(ch, n)) {
		case CH_DROP:
			tx->scan += (size_t)n;
			break;
		case CH_SPACE:
			tx->scan += (size_t)n;
			if (tx->word_len > 0) {
				put_word(tx, item);
				tx->pending_space = true;
				return true;
			}
			tx->pending_space = true;
			break;
		case CH_WORD:
			if (tx->word_len == 0 && n == 2 && (unsigned char)ch[0] == 0xC2 && (unsigned char)ch[1] == 0xAD) {
				tx->scan += (size_t)n; // a soft hyphen on its own, or at the start of a word, has nothing to break
				break;
			}
			if (tx->word_len + n > TEXTX_WORD_MAX) {
				// Too long: hand out what we have and carry on in a new word.
				put_word(tx, item);
				tx->word_space = false;
				tx->pending_space = false;
				return true;
			}
			if (tx->word_len == 0) {
				// No space in front of the first word of a block.
				tx->word_space = tx->pending_space && !tx->block_start;
				tx->pending_space = false;
				tx->block_start = false;
			}
			for (int i = 0; i < n; i++) tx->word[tx->word_len + i] = ch[i]; // 1 to 4 bytes
			tx->word_len += n;
			tx->scan += (size_t)n;
			// The rest of a run of plain ASCII letters belongs to the same word (decision 114): each of them would
			// take the same path through this switch. The places are kept in locals while the bytes are copied, or
			// they are stored and read again for each byte (see put_word, decision 120).
			{
				size_t at = tx->scan;
				int w = tx->word_len;
				char *word = tx->word;
				while (at < len && w < TEXTX_WORD_MAX) {
					unsigned char c = (unsigned char)text[at];
					if (c <= ' ' || c >= 0x80) break;
					word[w++] = (char)c;
					at++;
				}
				tx->scan = at;
				tx->word_len = w;
			}
			break;
		}
	}
	return false;
}

static void put_image(TextItem *item, const char *src) {
	item->kind = TEXT_IMAGE;
	snprintf(item->text, sizeof item->text, "%s", src ? src : "");
}

bool textx_next(TextExtractor *tx, TextItem *item) {
	if (tx->done) return false;
	item->text[0] = '\0';
	item->space_before = false;
	item->block = BLOCK_PARAGRAPH;
	item->level = 0;

	for (;;) {
		if (!tx->have_event) {
			tx->event = xml_next(&tx->xml);
			tx->have_event = true;
			tx->tag = tx->event == XML_START || tx->event == XML_END ? tag_info(tx->xml.name) : 0;
			tx->scan = 0;
			tx->anchor_done = false;
		}
		XmlReader *x = &tx->xml;

		if (tx->event == XML_EOF) {
			if (tx->word_len > 0) {
				put_word(tx, item);
				return true;
			}
			tx->done = true;
			item->kind = TEXT_END;
			return true;
		}

		if (tx->event == XML_TEXT) {
			if (tx->skip_depth > 0) {
				tx->have_event = false;
				continue;
			}
			// A block item has to come before the first word of a block.
			if (tx->need_block && tx->word_len == 0) {
				// Only if this piece has a word in it.
				size_t i = 0;
				bool has_word = false;
				while (i < x->text_len && !has_word) {
					int n = char_len((unsigned char)x->text[i]);
					if (i + (size_t)n > x->text_len) n = (int)(x->text_len - i);
					if (classify(x->text + i, n) == CH_WORD) has_word = true;
					i += (size_t)n;
				}
				if (!has_word) {
					tx->have_event = false;
					tx->pending_space = true;
					continue;
				}
				put_block(tx, item);
				return true;
			}
			if (scan_text(tx, item)) return true;
			tx->have_event = false;
			continue;
		}

		// A tag. Work out what it is.
		const char *name = x->name;
		unsigned tag = tx->tag;
		bool is_void = (tag & TAG_VOID) != 0;

		if (tx->event == XML_END) {
			if (is_void) {
				tx->have_event = false;
				continue;
			}
			if (tx->skip_depth > 0) {
				tx->skip_depth--;
				tx->have_event = false;
				if (tx->skip_depth == 0 && tx->skip_is_block) tx->need_block = true;
				continue;
			}
			BlockKind kind;
			int level;
			if (block_kind(tag, &kind, &level)) {
				// A block ends: flush the word first, then close it.
				if (tx->word_len > 0) {
					put_word(tx, item);
					return true;
				}
				pop_block(tx, name);
				tx->need_block = true;
			} else if (tag & TAG_CELL) {
				// Table cells are separated like words.
				if (tx->word_len > 0) {
					put_word(tx, item);
					return true;
				}
				tx->pending_space = true;
			}
			tx->have_event = false;
			continue;
		}

		// A start tag.
		if (tx->skip_depth > 0) {
			// Inside a skipped part, only images are reported.
			if (tag & TAG_IMAGE) {
				const char *href = xml_attr(x, "href");
				put_image(item, href);
				tx->have_event = false;
				if (!is_void) tx->skip_depth += 1;
				return true;
			}
			if (!is_void) tx->skip_depth++;
			tx->have_event = false;
			continue;
		}

		// Anything that is a break in the text first lets a pending word out.
		BlockKind kind;
		int level;
		bool is_block = block_kind(tag, &kind, &level);
		bool is_skip = (tag & TAG_SKIP) != 0;
		const char *type = xml_attr(x, "type"), *role = xml_attr(x, "role");
		bool is_pagebreak = (type && contains_word(type, "pagebreak")) || (role && contains_word(role, "doc-pagebreak"));
		bool is_br = (tag & TAG_BR) != 0, is_img = (tag & TAG_IMG) != 0;
		bool is_hr = (tag & TAG_HR) != 0;

		bool is_cell = (tag & TAG_CELL) != 0;
		if ((is_block || is_skip || is_br || is_img || is_hr || is_cell) && tx->word_len > 0) {
			put_word(tx, item);
			return true; // the tag is handled on the next call
		}

		// An id marks this position, after any word before the tag has been given.
		if (tx->want_anchors && !tx->anchor_done && !is_pagebreak) {
			const char *id = xml_attr(x, "id");
			if (id && id[0]) {
				tx->anchor_done = true;
				item->kind = TEXT_ANCHOR;
				snprintf(item->text, sizeof item->text, "%s", id);
				return true; // the tag itself is handled on the next call
			}
		}

		tx->have_event = false;
		if (is_hr) {
			item->kind = TEXT_BLOCK;
			item->block = BLOCK_RULE;
			tx->need_block = true;
			return true;
		}
		if (is_br) {
			item->kind = TEXT_LINEBREAK;
			return true;
		}
		if (is_img) {
			put_image(item, xml_attr(x, "src"));
			return true;
		}
		if (is_skip || is_pagebreak) {
			if (!is_void) tx->skip_depth = 1;
			tx->skip_is_block = is_skip;
			if (is_skip) tx->need_block = true;
			continue;
		}
		if (is_block) {
			push_block(tx, name, kind, level);
			tx->need_block = true;
			if (kind == BLOCK_ROW) tx->row_cells = 0;
			continue;
		}
		if (is_cell) {
			tx->pending_space = true;
			// The cells of a row are told apart by a bar between them (decision 089). Cells before the first
			// text of the row have nothing to separate.
			if (tx->row_cells++ > 0 && !tx->need_block) {
				item->kind = TEXT_WORD;
				memcpy(item->text, "|", 2);
				item->text_len = 1;
				item->space_before = true;
				tx->block_start = false;
				return true;
			}
		}
		// Everything else (b, i, span, a, ...) is inline and changes nothing.
	}
}
