// glMapBuffer after everything that changes which buffer is bound, how large it is or how
// it is flushed: the program must get memory for the whole buffer, and its writes must
// arrive in that buffer. Contexts that share objects and contexts that do not.
typedef unsigned int GLenum, GLuint;
typedef int GLint, GLsizei;
typedef long GLsizeiptr;
extern int printf(const char *, ...);
extern int CGLChoosePixelFormat(const int *, void **, GLint *);
extern int CGLCreateContext(void *, void *, void **);
extern int CGLDestroyContext(void *);
extern int CGLSetCurrentContext(void *);
extern GLenum glGetError(void);
extern void glGenBuffers(GLsizei, GLuint *);
extern void glDeleteBuffers(GLsizei, const GLuint *);
extern void glBindBuffer(GLenum, GLuint);
extern void glBindBufferARB(GLenum, GLuint);
extern void glBufferData(GLenum, GLsizeiptr, const void *, GLenum);
extern void glBufferParameteriAPPLE(GLenum, GLenum, GLint);
extern void glFlushMappedBufferRangeAPPLE(GLenum, GLsizeiptr, GLsizeiptr);
extern void glGetBufferSubData(GLenum, GLsizeiptr, GLsizeiptr, void *);
extern void glGetBufferParameteriv(GLenum, GLenum, GLint *);
extern void *glMapBuffer(GLenum, GLenum);
extern unsigned char glUnmapBuffer(GLenum);
extern void glPushClientAttrib(GLuint);
extern void glPopClientAttrib(void);
extern void glGenVertexArraysAPPLE(GLsizei, GLuint *);
extern void glBindVertexArrayAPPLE(GLuint);
extern void glDeleteVertexArraysAPPLE(GLsizei, const GLuint *);
enum { ARRAY = 0x8892, ELEMENT = 0x8893, UNPACK = 0x88EC, STREAM_DRAW = 0x88E0, STATIC_DRAW = 0x88E4, DYNAMIC_DRAW = 0x88E8,
	WRITE_ONLY = 0x88B9, READ_WRITE = 0x88BA, FLUSHING_UNMAP = 0x8A13, SERIALIZED_MODIFY = 0x8A12, BUFFER_SIZE = 0x8764,
	CLIENT_VERTEX_ARRAY_BIT = 2, CLIENT_PIXEL_STORE_BIT = 1 };

static void *format;
static int line;
#define CHECK(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); return 1; } } while (0)
#define FILLED(target, size) do { line = __LINE__; if (fill(target, size)) return 1; } while (0)

static void *context(void *share) { void *c = 0; return CGLCreateContext(format, share, &c) ? 0 : c; }
// write the whole buffer that should be bound, and read it back through GL
static int fill(GLenum target, int size)
{
	static unsigned char seed;
	GLint real = 0;
	unsigned char *p = glMapBuffer(target, WRITE_ONLY), b[3];
	seed += 7;
	if (!p) { printf("line %d: no mapping\n", line); return 1; }
	for (int i = 0; i < size; i++) p[i] = (unsigned char)(seed + i * 3);
	glFlushMappedBufferRangeAPPLE(target, 0, size);
	if (!glUnmapBuffer(target)) { printf("line %d: unmap\n", line); return 1; }
	glGetBufferParameteriv(target, BUFFER_SIZE, &real);
	glGetBufferSubData(target, 0, 1, b);
	glGetBufferSubData(target, size / 2, 1, b + 1);
	glGetBufferSubData(target, size - 1, 1, b + 2);
	if (real != size || b[0] != seed || b[1] != (unsigned char)(seed + size / 2 * 3) || b[2] != (unsigned char)(seed + (size - 1) * 3)) {
		printf("line %d: size %d, not %d, or wrong contents\n", line, real, size);
		return 1;
	}
	return 0;
}

int main(void)
{
	const int attributes[] = { 73, 0 };
	GLint n = 0;
	CHECK(!CGLChoosePixelFormat(attributes, &format, &n) && format);
	void *a = context(0), *b = context(a), *other = context(0);
	CHECK(a && b && other && !CGLSetCurrentContext(a));

	// size: none, larger, smaller, empty, again
	GLuint v[4];
	glGenBuffers(4, v);
	glBindBuffer(ARRAY, v[0]);
	glBufferData(ARRAY, 64, 0, STREAM_DRAW); FILLED(ARRAY, 64);
	glBufferData(ARRAY, 70000, 0, DYNAMIC_DRAW); FILLED(ARRAY, 70000);
	glBufferData(ARRAY, 100, 0, STATIC_DRAW); FILLED(ARRAY, 100);
	// refused calls change nothing
	glBufferData(ARRAY, 5000, 0, 0x1234); CHECK(glGetError()); FILLED(ARRAY, 100);
	glBufferData(ARRAY, -1, 0, STATIC_DRAW); CHECK(glGetError()); FILLED(ARRAY, 100);

	// two targets; the other spelling; no buffer
	glBindBufferARB(ELEMENT, v[1]);
	glBufferData(ELEMENT, 300, 0, STATIC_DRAW);
	FILLED(ELEMENT, 300); FILLED(ARRAY, 100);
	glBindBuffer(ARRAY, 0);
	CHECK(!glMapBuffer(ARRAY, WRITE_ONLY) && glGetError());
	glBindBuffer(UNPACK, v[0]); FILLED(UNPACK, 100);
	glBindBuffer(UNPACK, 0);

	// flush mode: set, kept or not by glBufferData, set back. Without it the unmap sends all.
	glBindBuffer(ARRAY, v[0]);
	glBufferParameteriAPPLE(ARRAY, FLUSHING_UNMAP, 0);
	glBufferParameteriAPPLE(ARRAY, SERIALIZED_MODIFY, 0);
	FILLED(ARRAY, 100); FILLED(ARRAY, 100);
	glBufferData(ARRAY, 200, 0, STREAM_DRAW); FILLED(ARRAY, 200);
	glBufferParameteriAPPLE(ARRAY, FLUSHING_UNMAP, 1);
	unsigned char *p = glMapBuffer(ARRAY, READ_WRITE), c = 0;
	CHECK(p); p[199] = 99; CHECK(glUnmapBuffer(ARRAY));
	glGetBufferSubData(ARRAY, 199, 1, &c); CHECK(c == 99);

	// saved client state
	glPushClientAttrib(CLIENT_VERTEX_ARRAY_BIT | CLIENT_PIXEL_STORE_BIT);
	glBindBuffer(ARRAY, v[2]); glBufferData(ARRAY, 900, 0, STATIC_DRAW); FILLED(ARRAY, 900);
	glPopClientAttrib();
	FILLED(ARRAY, 200);

	// a vertex array object has its own element buffer
	GLuint vao;
	glGenVertexArraysAPPLE(1, &vao);
	glBindVertexArrayAPPLE(vao);
	glBindBuffer(ELEMENT, v[2]); FILLED(ELEMENT, 900);
	glBindVertexArrayAPPLE(0); FILLED(ELEMENT, 300);
	glBindVertexArrayAPPLE(vao); FILLED(ELEMENT, 900);
	glDeleteVertexArraysAPPLE(1, &vao); FILLED(ELEMENT, 300);

	// a deleted buffer is no longer bound, and its name can come back
	glDeleteBuffers(1, &v[0]);
	CHECK(!glMapBuffer(ARRAY, WRITE_ONLY) && glGetError());
	glBindBuffer(ARRAY, v[0]); glBufferData(ARRAY, 33, 0, STATIC_DRAW); FILLED(ARRAY, 33);

	// each context has its bindings; shared objects change under both
	CGLSetCurrentContext(b);
	glBindBuffer(ARRAY, v[2]); FILLED(ARRAY, 900);
	glBindBuffer(ARRAY, v[0]); FILLED(ARRAY, 33);
	glBufferData(ARRAY, 4444, 0, STATIC_DRAW); FILLED(ARRAY, 4444);
	glBindBuffer(ARRAY, v[2]);
	CGLSetCurrentContext(a); glBindBuffer(ARRAY, v[0]); FILLED(ARRAY, 4444);
	CGLSetCurrentContext(b); FILLED(ARRAY, 900);

	// the same names in a context that does not share
	CGLSetCurrentContext(other);
	for (int i = 0; i < 4; i++) { glBindBuffer(ARRAY, v[i]); glBufferData(ARRAY, 11 + i, 0, STATIC_DRAW); }
	glBindBuffer(ARRAY, v[0]); FILLED(ARRAY, 11);
	CGLSetCurrentContext(a); FILLED(ARRAY, 4444);
	CHECK(!glGetError());

	// new contexts where old ones were
	for (int i = 0; i < 60; i++) {
		void *t = context(0);
		CHECK(t && !CGLSetCurrentContext(t));
		GLuint name;
		glGenBuffers(1, &name);
		CHECK(!glMapBuffer(ARRAY, WRITE_ONLY)); glGetError();
		glBindBuffer(ARRAY, name);
		if (i & 1) glBufferParameteriAPPLE(ARRAY, FLUSHING_UNMAP, 0);
		glBufferData(ARRAY, 50 + i, 0, STATIC_DRAW); FILLED(ARRAY, 50 + i);
		CGLSetCurrentContext(0); CGLDestroyContext(t);
	}
	return 0;
}
