// OpenGL calls that cannot be plain signature thunks: arrays of pointers,
// pointer results, and mapped buffers (host mappings sit above 4 GB, so the
// guest writes into a low shadow copy that we push back on flush/unmap).
#include <OpenGL/glu.h>
#include <OpenGL/OpenGL.h>
#include <OpenGL/gl.h>
#include <OpenGL/glext.h>
#include <string.h>
#include <pthread.h>
#include "thunks.h"
#include "gl_buffers.h"

// OpenGL 3.2 core names that gl.h does not declare (gl3.h cannot be mixed with it)
extern void *glMapBufferRange(GLenum target, GLintptr offset, GLsizeiptr length, GLbitfield access);
extern void glFlushMappedBufferRange(GLenum target, GLintptr offset, GLsizeiptr length);
#ifndef GL_MAP_READ_BIT
#define GL_MAP_READ_BIT 0x0001
#define GL_MAP_WRITE_BIT 0x0002
#define GL_MAP_INVALIDATE_RANGE_BIT 0x0004
#define GL_MAP_INVALIDATE_BUFFER_BIT 0x0008
#define GL_MAP_FLUSH_EXPLICIT_BIT 0x0010
#endif
#ifndef GL_COPY_READ_BUFFER
#define GL_COPY_READ_BUFFER 0x8F36
#define GL_COPY_WRITE_BUFFER 0x8F37
#endif
#ifndef GL_UNIFORM_BUFFER
#define GL_UNIFORM_BUFFER 0x8A11
#define GL_UNIFORM_BUFFER_BINDING 0x8A28
#endif
#ifndef GL_TEXTURE_BUFFER
#define GL_TEXTURE_BUFFER 0x8C2A
#define GL_TEXTURE_BINDING_BUFFER 0x8C2C
#endif
#ifndef GL_TRANSFORM_FEEDBACK_BUFFER
#define GL_TRANSFORM_FEEDBACK_BUFFER 0x8C8E
#define GL_TRANSFORM_FEEDBACK_BUFFER_BINDING 0x8C8F
#endif

// array of 32-bit guest pointers -> host array
static const void **ptrs(g32 arr, int n)
{
	const void **h = malloc(sizeof *h * (size_t)(n > 0 ? n : 1));
	for (int i = 0; i < n; i++) {
		g32 p = ((g32 *)G2H(arr))[i];
		h[i] = p ? G2H(p) : NULL;
	}
	return h;
}
static void t_glShaderSource(uint32_t *args, struct hres *r)
{
	(void)r;
	const void **s = ptrs(A(2), (int)A(1));
	glShaderSource(A(0), (GLsizei)A(1), (const GLchar *const *)s, A(3) ? G2H(A(3)) : NULL);
	free(s);
}
static void t_glShaderSourceARB(uint32_t *args, struct hres *r)
{
	(void)r;
	const void **s = ptrs(A(2), (int)A(1));
	glShaderSourceARB((GLhandleARB)(uintptr_t)A(0), (GLsizei)A(1), (const GLcharARB **)s, A(3) ? G2H(A(3)) : NULL);
	free(s);
}
static void t_glMultiDrawElements(uint32_t *args, struct hres *r)
{
	(void)r;
	// index "pointers" are offsets when an element buffer is bound: keep the values
	int n = (int)A(4);
	const void **h = malloc(sizeof *h * (size_t)(n > 0 ? n : 1));
	for (int i = 0; i < n; i++) h[i] = (const void *)(uintptr_t)((g32 *)G2H(A(3)))[i];
	glMultiDrawElements(A(0), G2H(A(1)), A(2), (const GLvoid *const *)h, n);
	free(h);
}
static void t_glTransformFeedbackVaryingsEXT(uint32_t *args, struct hres *r)
{
	(void)r;
	const void **s = ptrs(A(2), (int)A(1));
	glTransformFeedbackVaryingsEXT(A(0), (GLsizei)A(1), (const GLchar *const *)s, A(3));
	free(s);
}
extern void glTransformFeedbackVaryings(GLuint, GLsizei, const GLchar *const *, GLenum);
static void t_glTransformFeedbackVaryings(uint32_t *args, struct hres *r)
{
	(void)r;
	const void **varyings = ptrs(A(2), (GLsizei)A(1));
	glTransformFeedbackVaryings(A(0), (GLsizei)A(1), (const GLchar *const *)varyings, A(3));
	free(varyings);
}
static void t_glGetAttachedObjectsARB(uint32_t *args, struct hres *r)
{
	(void)r;
	int max = (int)A(1);
	GLhandleARB h[256];
	GLsizei n = 0;
	glGetAttachedObjectsARB((GLhandleARB)(uintptr_t)A(0), max < 256 ? max : 256, &n, h);
	if (A(2)) *(int32_t *)G2H(A(2)) = n;
	for (int i = 0; i < n; i++) ((uint32_t *)G2H(A(3)))[i] = (uint32_t)(uintptr_t)h[i];
}
// pointer queries: the values were set by the guest, so they fit in 32 bits
static void put_ptr(g32 dst, void *p) { *(g32 *)G2H(dst) = (g32)(uintptr_t)p; }
static void t_glGetPointerv(uint32_t *args, struct hres *r) { (void)r; void *p = NULL; glGetPointerv(A(0), &p); put_ptr(A(1), p); }
static void t_glGetVertexAttribPointerv(uint32_t *args, struct hres *r) { (void)r; void *p = NULL; glGetVertexAttribPointerv(A(0), A(1), &p); put_ptr(A(2), p); }

// glGetString results are kept for good: programs hold on to them. The
// version and extension strings can differ between contexts in one process.
extern const GLubyte *glGetStringi(GLenum name, GLuint index);
static pthread_mutex_t lk = PTHREAD_MUTEX_INITIALIZER;
struct gl_string { struct gl_string *next; g32 value; };
static struct gl_string *strings;

static g32 keep_string(const GLubyte *value)
{
	if (!value) return 0;
	pthread_mutex_lock(&lk);
	for (struct gl_string *item = strings; item; item = item->next) {
		if (!strcmp(G2H(item->value), (const char *)value)) {
			pthread_mutex_unlock(&lk);
			return item->value;
		}
	}
	g32 address = gstrdup((const char *)value);
	struct gl_string *item = malloc(sizeof(*item));
	if (item) {
		*item = (struct gl_string){strings, address};
		strings = item;
	}
	pthread_mutex_unlock(&lk);
	return address;
}

static void t_glGetString(uint32_t *args, struct hres *r) { RET(keep_string(glGetString(A(0)))); }
static void t_glGetStringi(uint32_t *args, struct hres *r) { RET(keep_string(glGetStringi(A(0), A(1)))); }

// ---- mapped buffers ---------------------------------------------------------
// One shadow per buffer object name, kept between maps and freed when the
// buffer is deleted. (Mapping state is per context in GL; the game uses one.)
struct mapping { GLuint buf; void *host; g32 shadow; uint32_t cap, size, off; int explicit_flush, flushed, write; };
static struct mapping *maps;
static uint32_t nmaps, capmaps;

static GLenum binding_of(GLenum target)
{
	switch (target) {
	case GL_ARRAY_BUFFER: return GL_ARRAY_BUFFER_BINDING;
	case GL_ELEMENT_ARRAY_BUFFER: return GL_ELEMENT_ARRAY_BUFFER_BINDING;
	case GL_PIXEL_PACK_BUFFER: return GL_PIXEL_PACK_BUFFER_BINDING;
	case GL_PIXEL_UNPACK_BUFFER: return GL_PIXEL_UNPACK_BUFFER_BINDING;
	case GL_COPY_READ_BUFFER: return GL_COPY_READ_BUFFER;		// the same names
	case GL_COPY_WRITE_BUFFER: return GL_COPY_WRITE_BUFFER;
	case GL_UNIFORM_BUFFER: return GL_UNIFORM_BUFFER_BINDING;
	case GL_TEXTURE_BUFFER: return GL_TEXTURE_BINDING_BUFFER;
	case GL_TRANSFORM_FEEDBACK_BUFFER: return GL_TRANSFORM_FEEDBACK_BUFFER_BINDING;
	default: die("glMapBuffer: unknown target %#x", target);
	}
}
static struct mapping *find_buf(GLuint b)
{
	for (uint32_t i = 0; i < nmaps; i++) if (maps[i].buf == b) return &maps[i];
	return NULL;
}
static struct mapping *mapping_for(GLenum target, int create)
{
	GLuint b = 0;
	if (!gl_bound_buffer(target, &b)) glGetIntegerv(binding_of(target), (GLint *)&b);
	struct mapping *m = find_buf(b);
	if (m || !create) return m;
	if (nmaps == capmaps) {
		capmaps = capmaps ? capmaps * 2 : 256;
		maps = realloc(maps, sizeof *maps * capmaps);
	}
	m = &maps[nmaps++];
	memset(m, 0, sizeof *m);
	m->buf = b;
	return m;
}
static void forget_buffers(GLsizei n, const GLuint *names)
{
	for (GLsizei i = 0; i < n; i++) {
		struct mapping *m = find_buf(names[i]);
		if (!m) continue;
		gfree(m->shadow);
		*m = maps[--nmaps];
	}
	gl_buffers_deleted(n, names);
}
static void t_glDeleteBuffers(uint32_t *args, struct hres *r)
{
	(void)r;
	forget_buffers((GLsizei)A(0), G2H(A(1)));
	glDeleteBuffers((GLsizei)A(0), G2H(A(1)));
}
static void t_glDeleteBuffersARB(uint32_t *args, struct hres *r)
{
	(void)r;
	forget_buffers((GLsizei)A(0), G2H(A(1)));
	glDeleteBuffersARB((GLsizei)A(0), G2H(A(1)));
}
static g32 shadow_map(GLenum target, void *host, uint32_t off, uint32_t size, int read, int write, int explicit_flush)
{
	if (!host) return 0;
	struct mapping *m = mapping_for(target, 1);
	if (m->cap < size) {
		gfree(m->shadow);
		m->cap = size;
		m->shadow = gmalloc(size ? size : 16);
	}
	m->host = host;
	m->size = size;
	m->off = off;
	m->write = write;
	m->explicit_flush = explicit_flush;
	m->flushed = 0;
	if (read) memcpy(G2H(m->shadow), host, size);
	return m->shadow;
}
static void t_glMapBuffer(uint32_t *args, struct hres *r)
{
	void *h = glMapBuffer(A(0), A(1));
	if (!h) {
		RET(0);
		return;
	}

	GLint size = 0, flushable = GL_TRUE;
	gl_buffer_info(A(0), &size, &flushable);
	RET(shadow_map(A(0), h, 0, (uint32_t)size, A(1) != GL_WRITE_ONLY, A(1) != GL_READ_ONLY, !flushable));
}
static void t_glFlushMappedBufferRangeAPPLE(uint32_t *args, struct hres *r)
{
	(void)r;
	struct mapping *m = mapping_for(A(0), 0);
	if (!m) return;
	memcpy((char *)m->host + A(1), (char *)G2H(m->shadow) + A(1), A(2));
	m->flushed = 1;
	glFlushMappedBufferRangeAPPLE(A(0), (GLintptr)A(1), (GLsizeiptr)A(2));
}
// target, offset, length, access. The shadow holds just the range. It starts
// as a copy of the range unless the program gives the range up (invalidate):
// at unmap the whole shadow goes back, and what the program did not write
// must not change.
static void t_glMapBufferRange(uint32_t *args, struct hres *r)
{
	GLbitfield access = A(3);
	void *h = glMapBufferRange(A(0), (GLintptr)(int32_t)A(1), (GLsizeiptr)(int32_t)A(2), access);
	int keep = !(access & (GL_MAP_INVALIDATE_RANGE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT));
	RET(shadow_map(A(0), h, A(1), A(2), (access & GL_MAP_READ_BIT) || keep, (access & GL_MAP_WRITE_BIT) != 0,
		(access & GL_MAP_FLUSH_EXPLICIT_BIT) != 0));
}
// offset is from the start of the mapped range
static void t_glFlushMappedBufferRange(uint32_t *args, struct hres *r)
{
	(void)r;
	struct mapping *m = mapping_for(A(0), 0);
	if (!m || !m->host) return;
	if (A(1) <= m->size && A(2) <= m->size - A(1))
		memcpy((char *)m->host + A(1), (char *)G2H(m->shadow) + A(1), A(2));
	m->flushed = 1;
	glFlushMappedBufferRange(A(0), (GLintptr)(int32_t)A(1), (GLsizeiptr)(int32_t)A(2));
}
static void t_glUnmapBuffer(uint32_t *args, struct hres *r)
{
	struct mapping *m = mapping_for(A(0), 0);
	if (m && m->write && !(m->explicit_flush && m->flushed))
		memcpy(m->host, G2H(m->shadow), m->size);
	if (m) m->host = NULL;
	RET(glUnmapBuffer(A(0)));
}
static void t_glGetBufferPointerv(uint32_t *args, struct hres *r)
{
	(void)r;
	struct mapping *m = mapping_for(A(0), 0);
	*(g32 *)G2H(A(2)) = m && m->host ? m->shadow : 0;
}

static struct hfn gls[] = {
	// GLU (still in OpenGL.framework): numbers and pointers to plain arrays
	G("_gluBuild1DMipmaps", gluBuild1DMipmaps, "i:uiiuup"),
	G("_gluBuild2DMipmaps", gluBuild2DMipmaps, "i:uiiiuup"),
	G("_gluScaleImage", gluScaleImage, "i:uiiupiiup"),
	G("_gluLookAt", gluLookAt, "v:ddddddddd"),
	G("_gluOrtho2D", gluOrtho2D, "v:dddd"), G("_gluPerspective", gluPerspective, "v:dddd"),
	G("_gluProject", gluProject, "i:dddpppppp"), G("_gluUnProject", gluUnProject, "i:dddpppppp"),
	G("_gluPickMatrix", gluPickMatrix, "v:ddddp"),
	G("_gluErrorString", gluErrorString, "S:u"), G("_gluGetString", gluGetString, "S:u"),
	R("_glShaderSource", t_glShaderSource), R("_glShaderSourceARB", t_glShaderSourceARB),
	R("_glMultiDrawElements", t_glMultiDrawElements), R("_glMultiDrawElementsEXT", t_glMultiDrawElements),
	R("_glTransformFeedbackVaryingsEXT", t_glTransformFeedbackVaryingsEXT),
	R("_glTransformFeedbackVaryings", t_glTransformFeedbackVaryings),
	R("_glGetAttachedObjectsARB", t_glGetAttachedObjectsARB),
	R("_glGetPointerv", t_glGetPointerv), R("_glGetPointervEXT", t_glGetPointerv),
	R("_glGetVertexAttribPointerv", t_glGetVertexAttribPointerv),
	R("_glGetVertexAttribPointervARB", t_glGetVertexAttribPointerv),
	R("_glGetString", t_glGetString), R("_glGetStringi", t_glGetStringi),
	R("_glMapBuffer", t_glMapBuffer), R("_glMapBufferARB", t_glMapBuffer),
	R("_glFlushMappedBufferRangeAPPLE", t_glFlushMappedBufferRangeAPPLE),
	R("_glMapBufferRange", t_glMapBufferRange), R("_glFlushMappedBufferRange", t_glFlushMappedBufferRange),
	R("_glUnmapBuffer", t_glUnmapBuffer), R("_glUnmapBufferARB", t_glUnmapBuffer),
	R("_glDeleteBuffers", t_glDeleteBuffers), R("_glDeleteBuffersARB", t_glDeleteBuffersARB),
	R("_glGetBufferPointerv", t_glGetBufferPointerv), R("_glGetBufferPointervARB", t_glGetBufferPointerv),
};

void thunks_gl_gen_init(void);
void thunks_gl_buffers_init(void);
void thunks_gl_params_init(void);
void thunks_gl_init(void) { REGISTER(gls); thunks_gl_buffers_init(); thunks_gl_params_init(); thunks_gl_gen_init(); }
