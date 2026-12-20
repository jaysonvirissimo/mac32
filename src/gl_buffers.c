// What the program last told OpenGL about its buffer objects. glMapBuffer needs the size
// and the flush mode of the bound buffer. With the multithreaded GL engine, asking GL
// makes the caller wait until the engine's thread has worked through its queue.
// Answers come from here only when they are certain; otherwise the caller asks GL.
// MAC32_GL_BUFFERS=0 always asks GL; =check asks too, and stops at a difference.
#include <OpenGL/OpenGL.h>
#include <OpenGL/gl.h>
#include <OpenGL/glext.h>
#include <os/lock.h>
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
struct context { struct context *next; CGLContextObj c; void *group; int known[TARGETS]; GLuint name[TARGETS]; };
static struct buffer *buffers[BUCKETS];
static struct context *contexts;
static os_unfair_lock lk = OS_UNFAIR_LOCK_INIT;
static unsigned age = 1;	// goes up when a buffer may have changed through a target we do not follow
static int any_deleted;		// from then on, a name can stand for two buffers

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
	if (s < 0 || mode() == OFF) return;
	os_unfair_lock_lock(&lk);
	struct context *x = current();
	// a name that GL did not make can be refused: then ask
	if (x) { x->known[s] = !name || find(x->group, name) ? BOUND : 0; x->name[s] = name; }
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
static void w_glPopClientAttrib(void) { glPopClientAttrib(); unknown(0, 3); }
static void w_glBindVertexArray(GLuint a) { glBindVertexArray(a); unknown(0, 1); }
static void w_glBindVertexArrayAPPLE(GLuint a) { glBindVertexArrayAPPLE(a); unknown(0, 1); }
static void w_glDeleteVertexArrays(GLsizei n, const GLuint *a) { glDeleteVertexArrays(n, a); unknown(0, 1); }
static void w_glDeleteVertexArraysAPPLE(GLsizei n, const GLuint *a) { glDeleteVertexArraysAPPLE(n, a); unknown(0, 1); }

static struct hfn fns[] = {
	G("_glGenBuffers", w_glGenBuffers, "v:ip"), G("_glGenBuffersARB", w_glGenBuffers, "v:ip"),
	G("_glBindBuffer", w_glBindBuffer, "v:uu"), G("_glBindBufferARB", w_glBindBuffer, "v:uu"),
	G("_glBufferData", w_glBufferData, "v:uipu"), G("_glBufferDataARB", w_glBufferData, "v:uipu"),
	G("_glBufferParameteriAPPLE", w_glBufferParameteriAPPLE, "v:uui"),
	G("_glPopClientAttrib", w_glPopClientAttrib, "v:"),
	G("_glBindVertexArray", w_glBindVertexArray, "v:u"), G("_glBindVertexArrayAPPLE", w_glBindVertexArrayAPPLE, "v:u"),
	G("_glDeleteVertexArrays", w_glDeleteVertexArrays, "v:ip"), G("_glDeleteVertexArraysAPPLE", w_glDeleteVertexArraysAPPLE, "v:ip"),
};
void thunks_gl_buffers_init(void) { REGISTER(fns); }
