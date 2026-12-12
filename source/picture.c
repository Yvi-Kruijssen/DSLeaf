#include "picture.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- Cache of shrunk pictures (decision 076) ----
#define CACHE_ENTRIES 4
#define CACHE_MAX_BYTES (256 * 192)

typedef struct {
	char path[EPUB_PATH_MAX];
	int area_w, area_h, w, h;
	uint8_t *pixels; // w * h palette entries, NULL if the entry is free
	uint32_t used;   // for choosing the oldest
	bool partial;    // the picture being decoded (decision 122): its rows are still coming, it is not found
} CacheEntry;

static CacheEntry cache[CACHE_ENTRIES];
static uint32_t cache_clock;
static char failed_path[EPUB_PATH_MAX]; // a picture that could not be decoded ahead of time: not tried again (decision 115)

static void job_abort(void);

void picture_cache_clear(void) {
	job_abort(); // (it may hold a part of an entry, and reads the book)
	failed_path[0] = '\0';
	for (int i = 0; i < CACHE_ENTRIES; i++) {
		free(cache[i].pixels);
		cache[i].pixels = NULL;
	}
}

static CacheEntry *cache_find(const char *path, int aw, int ah) {
	for (int i = 0; i < CACHE_ENTRIES; i++) {
		CacheEntry *e = &cache[i];
		if (e->pixels && !e->partial && e->area_w == aw && e->area_h == ah && strcmp(e->path, path) == 0) return e;
	}
	return NULL;
}

// Fills the entry for a picture being decoded, so the rows can be copied into it.
typedef struct {
	PicRowFn row;
	PicSizeFn size;
	void *user;
	CacheEntry *entry; // NULL when the picture could not be given room
	const CtImage *image;
	int aw, ah;
} Tee;

static void tee_size(void *u, int w, int h) {
	Tee *t = u;
	if (t->size) t->size(t->user, w, h);
	if ((size_t)w * (size_t)h > CACHE_MAX_BYTES) return;
	CacheEntry *e = NULL;
	for (int i = 0; i < CACHE_ENTRIES; i++) {
		if (cache[i].partial) continue; // (there is none: one picture is decoded at a time)
		if (!cache[i].pixels) { e = &cache[i]; break; }
		if (!e || cache[i].used < e->used) e = &cache[i];
	}
	if (!e) return;
	free(e->pixels);
	e->pixels = malloc((size_t)w * (size_t)h);
	if (!e->pixels) return;
	snprintf(e->path, sizeof e->path, "%s", t->image->path);
	e->area_w = t->aw;
	e->area_h = t->ah;
	e->w = w;
	e->h = h;
	e->used = ++cache_clock;
	e->partial = true; // until the last row is in
	t->entry = e;
}

static bool tee_row(void *u, int y, int w, const uint8_t *idx) {
	Tee *t = u;
	if (t->entry && y < t->entry->h && w == t->entry->w) memcpy(t->entry->pixels + (size_t)y * (size_t)w, idx, (size_t)w);
	return t->row(t->user, y, w, idx);
}

#ifndef JPEG_OVERSAMPLE_PERCENT
#define JPEG_OVERSAMPLE_PERCENT 150
#endif

// ---- The picture being decoded (decision 122) ----
// One picture at a time is decoded, in steps (jpeg_step, png_step). A picture decoded ahead that a key interrupts is
// kept half done, and the next idle moment goes on with it instead of starting again; when its page is shown first,
// the rest is decoded then. Anything else that decodes a picture, clears the cache or closes the book ends it.
typedef struct {
	bool active;
	Epub *book;
	CtImage image;   // a copy: the reader's may change while the picture waits
	int area_w, area_h;
	ZipStream zs;    // holds the 34 KB inflater of the zip stream
	PicSink ps;
	Tee tee;
	JpegJob *jpeg;
	PngJob *png;
} Job;

static Job job;

static size_t read_zip(void *user, uint8_t *buf, size_t cap) {
	int n = zip_stream_read((ZipStream *)user, buf, cap);
	return n < 0 ? 0 : (size_t)n;
}

// Ends the job with `result`: a picture that did not finish is not kept.
static DecResult job_finish(DecResult result) {
	if (result == DEC_OK && !picsink_finish(&job.ps)) result = DEC_STOPPED;
	jpeg_end(job.jpeg);
	png_end(job.png);
	job.jpeg = NULL;
	job.png = NULL;
	picsink_close(&job.ps);
	zip_stream_close(&job.zs);
	CacheEntry *e = job.tee.entry;
	if (e) {
		e->partial = false;
		if (result != DEC_OK) {
			free(e->pixels);
			e->pixels = NULL;
		}
	}
	job.tee.entry = NULL;
	job.active = false;
	return result;
}

static void job_abort(void) {
	if (job.active) job_finish(DEC_STOPPED);
}

static bool job_is(const Epub *book, const CtImage *image, int area_w, int area_h) {
	return job.active && job.book == book && job.area_w == area_w && job.area_h == area_h &&
	       strcmp(job.image.path, image->path) == 0;
}

// Starts decoding a picture that is not in the cache: DEC_MORE, or why it could not be begun. Ends any other job.
static DecResult job_start(Epub *book, const CtImage *image, int area_w, int area_h, PicRowFn put_row,
                           PicSizeFn put_size, void *user) {
	job_abort();
	job.book = book;
	job.image = *image;
	job.area_w = area_w;
	job.area_h = area_h;
	job.tee = (Tee){ put_row, put_size, user, NULL, &job.image, area_w, area_h };
	if (!epub_image_open(book, image->path, &job.zs)) return DEC_BAD;
	job.active = true;

	ImageSink sink;
	picsink_init(&job.ps, area_w, area_h, tee_row, tee_size, &job.tee, &sink);
	DecResult result;
	if (image->info.kind == IMAGE_PNG) result = png_begin(&job.png, read_zip, &job.zs, &image->info, &sink);
	else {
		// A JPEG is decoded no smaller than the size it will be shown at, which is the picture shrunk to fit the area
		// (a tall picture is much narrower than the area): this was the whole area before, which made tall pictures
		// decode at four times the size they needed (decision 112).
		int fit_w, fit_h;
		image_fit(image->info.width, image->info.height, area_w, area_h, &fit_w, &fit_h);
		result = jpeg_begin(&job.jpeg, read_zip, &job.zs, &image->info, fit_w * JPEG_OVERSAMPLE_PERCENT / 100,
		                    fit_h * JPEG_OVERSAMPLE_PERCENT / 100, &sink);
	}
	return result == DEC_MORE ? DEC_MORE : job_finish(result);
}

// Decodes the next piece of the job: DEC_MORE, or how it ended (then the job is over).
static DecResult job_step(void) {
	DecResult result = job.jpeg ? jpeg_step(job.jpeg) : png_step(job.png);
	return result == DEC_MORE ? DEC_MORE : job_finish(result);
}

DecResult picture_decode(Epub *book, const CtImage *image, int area_w, int area_h, PicRowFn put_row,
                         PicSizeFn put_size, void *user) {
	if (image->info.kind == IMAGE_JPEG && image->info.progressive) return DEC_UNSUPPORTED;

	// Being decoded ahead and kept as it comes: the rest of it, and then it is shown from the cache.
	if (job_is(book, image, area_w, area_h) && job.tee.entry) {
		DecResult result;
		do result = job_step();
		while (result == DEC_MORE);
		if (result != DEC_OK) return result;
	}
	CacheEntry *hit = cache_find(image->path, area_w, area_h);
	if (hit) {
		hit->used = ++cache_clock;
		if (put_size) put_size(user, hit->w, hit->h);
		for (int y = 0; y < hit->h; y++) {
			if (!put_row(user, y, hit->w, hit->pixels + (size_t)y * (size_t)hit->w)) return DEC_STOPPED;
		}
		return DEC_OK;
	}
	DecResult result = job_start(book, image, area_w, area_h, put_row, put_size, user);
	while (result == DEC_MORE) result = job_step();
	return result;
}

static bool no_row(void *user, int y, int w, const uint8_t *idx) {
	(void)user;
	(void)y;
	(void)w;
	(void)idx;
	return true;
}

bool picture_cached(const CtImage *image, int area_w, int area_h) {
	return image && cache_find(image->path, area_w, area_h) != NULL;
}

DecResult picture_prefetch(Epub *book, const CtImage *image, int area_w, int area_h, bool (*stop)(void *user), void *user) {
	if (!image) return DEC_BAD;
	if (image->info.kind == IMAGE_JPEG && image->info.progressive) return DEC_UNSUPPORTED;
	if (cache_find(image->path, area_w, area_h)) return DEC_OK;
	if (failed_path[0] && strcmp(failed_path, image->path) == 0) return DEC_BAD;
	DecResult result = DEC_MORE;
	if (!job_is(book, image, area_w, area_h)) result = job_start(book, image, area_w, area_h, no_row, NULL, NULL);
	// A piece at a time while nothing asks to stop; a stop leaves the job where it is, for the next call (decision 122).
	while (result == DEC_MORE) {
		if (stop(user)) {
			// Except an interlaced PNG, which is decoded whole before its rows come (up to 600 KB): that much is not
			// held while the book is read and counted meanwhile, and it starts again next time, as all did before.
			if (image->info.kind == IMAGE_PNG && image->info.progressive) job_abort();
			return DEC_STOPPED;
		}
		result = job_step();
	}
	// A picture that cannot be decoded, or that could not be kept (no memory for it), would be decoded again in every
	// idle moment: it is left for when its page is shown.
	if ((result != DEC_OK && result != DEC_STOPPED) || (result == DEC_OK && !cache_find(image->path, area_w, area_h))) {
		snprintf(failed_path, sizeof failed_path, "%s", image->path);
	}
	return result;
}

const char *picture_error_text(DecResult result) {
	switch (result) {
	case DEC_UNSUPPORTED: return "Picture not supported";
	case DEC_MEMORY: return "Picture too large";
	case DEC_OK: return "";
	default: return "Picture damaged";
	}
}
