// What the program last told OpenGL about its buffer objects. glMapBuffer needs the size
// and the flush mode of the bound buffer. With the multithreaded GL engine, asking GL
// makes the caller wait until the engine's thread has worked through its queue.
// Answers come from here only when they are certain; otherwise the caller asks GL.
// MAC32_GL_BUFFERS=0 always asks GL; =check asks too, and stops at a difference.
#include <OpenGL/OpenGL.h>
#include <OpenGL/gl.h>
#include <OpenGL/glext.h>
#include <os/lock.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include "thunks.h"
#include "gl_buffers.h"

extern void glBindVertexArray(GLuint array);
extern void glDeleteVertexArrays(GLsizei n, const GLuint *arrays);

enum { BUCKETS = 1024, TARGETS = 4, OFF = 1, ON, CHECK };
// size_known and flush_known: 0, or the age in which the value was noted
struct buffer { struct buffer *next; void *group; GLuint name; unsigned size_known, flush_known; GLint size, flush; };
// known: how the name in a binding was learned. A name can be given to a new buffer while the
// old one is still bound somewhere (in another context, or in a vertex array object). GL then
// reports the same name for both, so only the program's own glBindBuffer tells which one it is.
enum { ASKED = 1, BOUND };
enum { ROW_LENGTH, SKIP_ROWS, SKIP_PIXELS, ALIGNMENT, UNPACKS };
enum { UPLOADS = 9, SMALLEST = 1 << 16 };	// 64 KB, 128 KB, ... 16 MB
struct context {
	struct context *next; CGLContextObj c; void *group;
	int known[TARGETS]; GLuint name[TARGETS];
	int unpack_known[UNPACKS]; GLint unpack[UNPACKS];	// glPixelStorei
	GLuint upload[UPLOADS];					// our own buffers, see "texture uploads"
	int upload_sure[UPLOADS];				// GL said that this one has its full size
};
static struct buffer *buffers[BUCKETS];
static struct context *contexts;
static os_unfair_lock lk = OS_UNFAIR_LOCK_INIT;
static unsigned age = 1;	// goes up when a buffer may have changed through a target we do not follow
static int any_deleted;		// from then on, a name can stand for two buffers
static int names_from_gl, own_names;	// the program got buffer names from GL; it bound one that it did not get there

static int mode(void)
{
	static int m;
	if (!m) { const char *e = getenv("MAC32_GL_BUFFERS"); m = !e ? ON : !strcmp(e, "0") ? OFF : !strcmp(e, "check") ? CHECK : ON; }
	return m;
}
static int slot(GLenum target)
{
	switch (target) {
	case GL_ARRAY_BUFFER: return 0;
	case GL_ELEMENT_ARRAY_BUFFER: return 1;
	case GL_PIXEL_PACK_BUFFER: return 2;
	case GL_PIXEL_UNPACK_BUFFER: return 3;
	default: return -1;
	}
}
static GLint ask_binding(int s)
{
	static const GLenum q[TARGETS] = { GL_ARRAY_BUFFER_BINDING, GL_ELEMENT_ARRAY_BUFFER_BINDING, GL_PIXEL_PACK_BUFFER_BINDING, GL_PIXEL_UNPACK_BUFFER_BINDING };
	GLint b = 0;
	glGetIntegerv(q[s], &b);
	return b;
}

// ---- tables; the lock is held ----
static struct buffer **bucket(void *group, GLuint name) { return &buffers[(name ^ (uintptr_t)group >> 6) % BUCKETS]; }
static struct buffer *find(void *group, GLuint name)
{
	struct buffer *b = *bucket(group, name);
	while (b && (b->name != name || b->group != group)) b = b->next;
	return b;
}
static struct buffer *add(void *group, GLuint name)
{
	struct buffer *b = find(group, name), **at = bucket(group, name);
	if (b || !(b = calloc(1, sizeof *b))) return b;
	b->group = group; b->name = name; b->next = *at;
	return *at = b;
}
static struct context *current(void)
{
	CGLContextObj c = CGLGetCurrentContext();
	if (!c) return NULL;
	struct context *x = contexts;
	while (x && x->c != c) x = x->next;
	if (x || !(x = calloc(1, sizeof *x))) return x;
	x->c = c; x->group = CGLGetShareGroup(c); x->next = contexts;
	return contexts = x;
}
// is the buffer bound at s the one that our record of its name describes?
static int certain(struct context *x, int s) { return x->known[s] == BOUND || !any_deleted; }
static void new_age(void) { os_unfair_lock_lock(&lk); if (!++age) age = 1; os_unfair_lock_unlock(&lk); }
static void forget_group(void *group)
{
	for (int i = 0; i < BUCKETS; i++)
		for (struct buffer **p = &buffers[i], *b; (b = *p); )
			if (b->group == group) { *p = b->next; free(b); } else p = &b->next;
}

// ---- for the mapping code ----
// the bound buffer's name: 1 if it was known, 0 if GL was asked
static GLuint binding(int s)
{
	os_unfair_lock_lock(&lk);
	struct context *x = mode() != OFF ? current() : NULL;
	int known = x && x->known[s];
	GLuint name = known ? x->name[s] : 0;
	os_unfair_lock_unlock(&lk);
	if (known && mode() != CHECK) return name;
	GLuint real = (GLuint)ask_binding(s);
	if (known && real != name) die("gl_buffers: binding %d is %u, not %u", s, real, name);
	if (x) {
		os_unfair_lock_lock(&lk);
		if ((x = current()) && !(x->known[s] && x->name[s] == real)) { x->known[s] = ASKED; x->name[s] = real; }
		os_unfair_lock_unlock(&lk);
	}
	return real;
}
int gl_bound_buffer(GLenum target, GLuint *name)
{
	int s = slot(target);
	if (s < 0) return 0;
	*name = binding(s);
	return 1;
}
void gl_buffer_info(GLenum target, GLint *size, GLint *flush)
{
	int s = slot(target), known = 0;
	GLuint name = s >= 0 && mode() != OFF ? binding(s) : 0;
	if (name) {
		os_unfair_lock_lock(&lk);
		struct context *x = current();
		struct buffer *b = x ? find(x->group, name) : NULL;
		if (b && certain(x, s) && b->size_known == age && b->flush_known == age) { known = 1; *size = b->size; *flush = b->flush; }
		os_unfair_lock_unlock(&lk);
	}
	if (known && mode() != CHECK) return;
	GLint real_size = 0, real_flush = GL_TRUE;
	glGetBufferParameteriv(target, GL_BUFFER_SIZE, &real_size);
	glGetBufferParameteriv(target, GL_BUFFER_FLUSHING_UNMAP_APPLE, &real_flush);
	if (known && (real_size != *size || !real_flush != !*flush))
		die("gl_buffers: buffer %u has size %d flush %d, not %d %d", name, real_size, real_flush, *size, *flush);
	*size = real_size;
	*flush = real_flush;
	if (!name) return;
	os_unfair_lock_lock(&lk);
	struct context *x = current();
	struct buffer *b = x && certain(x, s) ? add(x->group, name) : NULL;
	if (b) { b->size_known = b->flush_known = age; b->size = real_size; b->flush = real_flush; }
	os_unfair_lock_unlock(&lk);
}

// ---- contexts (src/apple.m) ----
// c is new: whatever is here under its address belongs to an old one
void gl_buffers_new_context(void *c, int shared)
{
	os_unfair_lock_lock(&lk);
	for (struct context **p = &contexts, *x; (x = *p); ) if (x->c == c) { *p = x->next; free(x); } else p = &x->next;
	if (!shared) forget_group(CGLGetShareGroup(c));
	os_unfair_lock_unlock(&lk);
}

// ---- the calls that change the state ----
static void unknown(int from, int to)
{
	os_unfair_lock_lock(&lk);
	struct context *x = current();
	for (int s = from; x && s <= to; s++) x->known[s] = 0;
	os_unfair_lock_unlock(&lk);
}
static void w_glGenBuffers(GLsizei n, GLuint *names)
{
	glGenBuffers(n, names);
	os_unfair_lock_lock(&lk);
	struct context *x = current();
	names_from_gl = 1;
	for (GLsizei i = 0; x && names && i < n; i++) {
		struct buffer *b = names[i] ? add(x->group, names[i]) : NULL;
		if (b) b->size_known = b->flush_known = 0;
	}
	os_unfair_lock_unlock(&lk);
}
static void w_glBindBuffer(GLenum target, GLuint name)
{
	glBindBuffer(target, name);
	int s = slot(target);
	if (mode() == OFF) return;
	os_unfair_lock_lock(&lk);
	struct context *x = current();
	if (name && x && !find(x->group, name)) own_names = 1;
	// a name that GL did not make can be refused: then ask
	if (x && s >= 0) { x->known[s] = !name || find(x->group, name) ? BOUND : 0; x->name[s] = name; }
	os_unfair_lock_unlock(&lk);
}
static void w_glBufferData(GLenum target, GLsizeiptr size, const void *data, GLenum usage)
{
	glBufferData(target, size, data, usage);
	int s = slot(target);
	if (mode() == OFF) return;
	if (s < 0) { new_age(); return; }
	GLuint name = binding(s);
	// a refused call keeps the old size: large sizes and unusual values are left to GL
	int sure = size >= 0 && size <= 64 << 20 && usage >= GL_STREAM_DRAW && usage <= GL_DYNAMIC_COPY && (usage & 3) != 3;
	os_unfair_lock_lock(&lk);
	struct context *x = current();
	struct buffer *b = x && name ? add(x->group, name) : NULL;
	if (b) { b->size_known = sure && certain(x, s) ? age : 0; b->size = (GLint)size; }
	os_unfair_lock_unlock(&lk);
}
static void w_glBufferParameteriAPPLE(GLenum target, GLenum what, GLint value)
{
	glBufferParameteriAPPLE(target, what, value);
	int s = slot(target);
	if (what != GL_BUFFER_FLUSHING_UNMAP_APPLE || mode() == OFF) return;
	if (s < 0) { new_age(); return; }
	GLuint name = binding(s);
	os_unfair_lock_lock(&lk);
	struct context *x = current();
	struct buffer *b = x && name ? add(x->group, name) : NULL;
	if (b) { b->flush_known = (value == 0 || value == 1) && certain(x, s) ? age : 0; b->flush = value; }
	os_unfair_lock_unlock(&lk);
}
// the mapping code calls this before GL deletes the names
void gl_buffers_deleted(GLsizei n, const GLuint *names)
{
	os_unfair_lock_lock(&lk);
	struct context *x = current();
	for (GLsizei i = 0; x && i < n; i++) {
		if (!names[i]) continue;
		any_deleted = 1;
		for (struct buffer **p = bucket(x->group, names[i]), *b; (b = *p); )
			if (b->name == names[i] && b->group == x->group) { *p = b->next; free(b); } else p = &b->next;
		for (struct context *y = contexts; y; y = y->next)
			for (int s = 0; s < TARGETS; s++) if (y->group == x->group && y->name[s] == names[i]) y->known[s] = 0;
	}
	os_unfair_lock_unlock(&lk);
}
static void w_glPopClientAttrib(void)
{
	glPopClientAttrib();
	unknown(0, 3);
	os_unfair_lock_lock(&lk);
	struct context *x = current();
	if (x) memset(x->unpack_known, 0, sizeof x->unpack_known);
	os_unfair_lock_unlock(&lk);
}
static void w_glBindVertexArray(GLuint a) { glBindVertexArray(a); unknown(0, 1); }
static void w_glBindVertexArrayAPPLE(GLuint a) { glBindVertexArrayAPPLE(a); unknown(0, 1); }
static void w_glDeleteVertexArrays(GLsizei n, const GLuint *a) { glDeleteVertexArrays(n, a); unknown(0, 1); }
static void w_glDeleteVertexArraysAPPLE(GLsizei n, const GLuint *a) { glDeleteVertexArraysAPPLE(n, a); unknown(0, 1); }

// ---- texture uploads ----
// glTexSubImage2D from the program's memory makes the caller wait until the multithreaded
// engine's thread has worked through its queue, because GL reads the memory there. From a
// pixel buffer it does not wait. So copy the pixels to a buffer of our own first. GL takes
// them with the same glPixelStorei values, so the copy has the same layout.
// GL can refuse new storage and keep the old one, and asking it each time would be the wait
// again. So there is a buffer for each power of two, which always gets that size: GL is asked
// once, and storage that it keeps later is just as large.
// MAC32_GL_UPLOADS=0 passes the call on as it is.
static const GLenum unpack_names[UNPACKS] = { GL_UNPACK_ROW_LENGTH, GL_UNPACK_SKIP_ROWS, GL_UNPACK_SKIP_PIXELS, GL_UNPACK_ALIGNMENT };
static void note_unpack(GLenum what, int sure, GLint value)
{
	for (int i = 0; i < UNPACKS; i++) {
		if (unpack_names[i] != what) continue;
		os_unfair_lock_lock(&lk);
		struct context *x = current();
		if (x) { x->unpack_known[i] = sure; x->unpack[i] = value; }
		os_unfair_lock_unlock(&lk);
	}
}
static void w_glPixelStorei(GLenum what, GLint value)
{
	glPixelStorei(what, value);
	// GL refuses other values and keeps the old one
	note_unpack(what, what == GL_UNPACK_ALIGNMENT ? value == 1 || value == 2 || value == 4 || value == 8 : value >= 0, value);
}
static void w_glPixelStoref(GLenum what, GLfloat value)
{
	glPixelStoref(what, value);
	note_unpack(what, 0, 0);
}
static void unpack_state(GLint v[UNPACKS])
{
	int known[UNPACKS] = { 0 };
	os_unfair_lock_lock(&lk);
	struct context *x = current();
	if (x) { memcpy(known, x->unpack_known, sizeof known); memcpy(v, x->unpack, sizeof x->unpack); }
	os_unfair_lock_unlock(&lk);
	for (int i = 0; i < UNPACKS; i++) {
		if (known[i]) continue;
		v[i] = 0;
		glGetIntegerv(unpack_names[i], &v[i]);
		note_unpack(unpack_names[i], 1, v[i]);
	}
}
// bytes of one pixel in the program's memory; 0 for what is not handled here
static size_t pixel_bytes(GLenum format, GLenum type)
{
	size_t n;
	switch (format) {
	case GL_RED: case GL_GREEN: case GL_BLUE: case GL_ALPHA: case GL_LUMINANCE: n = 1; break;
	case GL_LUMINANCE_ALPHA: case 0x8227 /* GL_RG */: n = 2; break;
	case GL_RGB: case GL_BGR: n = 3; break;
	case GL_RGBA: case GL_BGRA: n = 4; break;
	default: return 0;
	}
	switch (type) {
	case GL_UNSIGNED_BYTE: case GL_BYTE: return n;
	case GL_UNSIGNED_SHORT: case GL_SHORT: case GL_HALF_FLOAT_ARB: return n * 2;
	case GL_UNSIGNED_INT: case GL_INT: case GL_FLOAT: return n * 4;
	case GL_UNSIGNED_SHORT_5_6_5: case GL_UNSIGNED_SHORT_5_6_5_REV: return n == 3 ? 2 : 0;
	case GL_UNSIGNED_SHORT_4_4_4_4: case GL_UNSIGNED_SHORT_4_4_4_4_REV:
	case GL_UNSIGNED_SHORT_5_5_5_1: case GL_UNSIGNED_SHORT_1_5_5_5_REV: return n == 4 ? 2 : 0;
	case GL_UNSIGNED_INT_8_8_8_8: case GL_UNSIGNED_INT_8_8_8_8_REV:
	case GL_UNSIGNED_INT_10_10_10_2: case GL_UNSIGNED_INT_2_10_10_10_REV: return n == 4 ? 4 : 0;
	default: return 0;
	}
}
// an upload goes to GL as it is; say why, once for each reason
static int as_it_is(int reason, const char *why, GLsizei w, GLsizei h, GLenum format, GLenum type)
{
	static _Atomic int said;
	if (verbose && !(atomic_fetch_or(&said, 1 << reason) & 1 << reason))
		LOG("texture upload not through a pixel buffer: %s (%d x %d, format %#x type %#x)\n", why, w, h, format, type);
	return 0;
}
// 1: the pixels are in our buffer, which is now bound
static int fill_upload(GLsizei w, GLsizei h, GLenum format, GLenum type, const char *pixels)
{
	static int off = -1;
	if (off < 0) { const char *e = getenv("MAC32_GL_UPLOADS"); off = e && !strcmp(e, "0"); }
	size_t pixel = pixel_bytes(format, type);
	GLint threaded = 0, v[UNPACKS];
	CGLContextObj c = CGLGetCurrentContext();
	if (off || mode() == OFF || !pixels || w <= 0 || h <= 0 || !c || CGLIsEnabled(c, kCGLCEMPEngine, &threaded)) return 0;
#define AS_IT_IS(reason, why) return as_it_is(reason, why, w, h, format, type)
	if (!threaded) AS_IT_IS(0, "GL is not multithreaded");
	if (!pixel || w > 16384 || h > 16384) AS_IT_IS(1, "format or size");
	// our buffer's name must come from GL, and must not be one that the program picks by itself
	if (!names_from_gl) AS_IT_IS(2, "the program has no buffers yet");
	if (own_names) AS_IT_IS(3, "the program uses buffer names that GL did not make");
	if (binding(3)) return 0;
	unpack_state(v);
	if (v[ALIGNMENT] < 1 || v[ROW_LENGTH] > 1 << 16 || v[SKIP_ROWS] > 1 << 16 || v[SKIP_PIXELS] > 1 << 16) AS_IT_IS(4, "glPixelStorei values");
	size_t row = (size_t)(v[ROW_LENGTH] ? v[ROW_LENGTH] : w) * pixel;
	row = (row + v[ALIGNMENT] - 1) / v[ALIGNMENT] * v[ALIGNMENT];
	// only what GL reads: the program need not own the memory before and after it
	size_t start = v[SKIP_ROWS] * row + v[SKIP_PIXELS] * pixel, end = start + (h - 1) * row + w * pixel;
	// GL wants room for the padding of the last row too
	size_t size = (v[SKIP_ROWS] + h) * row + v[SKIP_PIXELS] * pixel;
	if (size > (size_t)SMALLEST << (UPLOADS - 1)) AS_IT_IS(5, "over 16 MB");
	// rows that overlap: the last one ends after our buffer, and GL refuses to read it from there
	if (end > size) AS_IT_IS(6, "row length below the width");
	int k = 0, first = 1;
	while (size > (size_t)SMALLEST << k) k++;
	GLsizeiptr full = (GLsizeiptr)SMALLEST << k;
	os_unfair_lock_lock(&lk);
	struct context *x = current();
	GLuint name = x ? x->upload[k] : 0;
	int sure = x ? x->upload_sure[k] : 0;
	for (int i = 0; x && i < UPLOADS; i++) if (x->upload[i]) first = 0;
	os_unfair_lock_unlock(&lk);
	if (!name) {
		glGenBuffers(1, &name);
		os_unfair_lock_lock(&lk);
		if ((x = current())) x->upload[k] = name;
		os_unfair_lock_unlock(&lk);
		if (!x || !name) return 0;
		if (first) LOG("texture uploads go through pixel buffer %u (first: %d x %d, format %#x type %#x)\n", name, w, h, format, type);
	}
	glBindBuffer(GL_PIXEL_UNPACK_BUFFER, name);
	glBufferData(GL_PIXEL_UNPACK_BUFFER, full, NULL, GL_STREAM_DRAW);	// new storage: GL may still read the old one
	if (!sure) {
		GLint has = 0;
		glGetBufferParameteriv(GL_PIXEL_UNPACK_BUFFER, GL_BUFFER_SIZE, &has);
		if (has != full) { glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0); AS_IT_IS(7, "GL has no memory for the buffer"); }
		os_unfair_lock_lock(&lk);
		if ((x = current())) x->upload_sure[k] = 1;
		os_unfair_lock_unlock(&lk);
	}
	char *to = glMapBuffer(GL_PIXEL_UNPACK_BUFFER, GL_WRITE_ONLY);
	if (to) memcpy(to + start, pixels + start, end - start);
	if (to && glUnmapBuffer(GL_PIXEL_UNPACK_BUFFER)) return 1;
	glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
	return 0;
}
static void w_glTexSubImage2D(GLenum target, GLint level, GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLenum type, const void *pixels)
{
	int ours = fill_upload(w, h, format, type, pixels);
	glTexSubImage2D(target, level, x, y, w, h, format, type, ours ? NULL : pixels);
	if (ours) glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
}

static struct hfn fns[] = {
	G("_glTexSubImage2D", w_glTexSubImage2D, "v:uiiiiiuup"),
	G("_glPixelStorei", w_glPixelStorei, "v:ui"), G("_glPixelStoref", w_glPixelStoref, "v:uf"),
	G("_glGenBuffers", w_glGenBuffers, "v:ip"), G("_glGenBuffersARB", w_glGenBuffers, "v:ip"),
	G("_glBindBuffer", w_glBindBuffer, "v:uu"), G("_glBindBufferARB", w_glBindBuffer, "v:uu"),
	G("_glBufferData", w_glBufferData, "v:uipu"), G("_glBufferDataARB", w_glBufferData, "v:uipu"),
	G("_glBufferParameteriAPPLE", w_glBufferParameteriAPPLE, "v:uui"),
	G("_glPopClientAttrib", w_glPopClientAttrib, "v:"),
	G("_glBindVertexArray", w_glBindVertexArray, "v:u"), G("_glBindVertexArrayAPPLE", w_glBindVertexArrayAPPLE, "v:u"),
	G("_glDeleteVertexArrays", w_glDeleteVertexArrays, "v:ip"), G("_glDeleteVertexArraysAPPLE", w_glDeleteVertexArraysAPPLE, "v:ip"),
};
void thunks_gl_buffers_init(void) { REGISTER(fns); }
