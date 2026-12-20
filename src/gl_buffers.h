// see gl_buffers.c
#include <OpenGL/gltypes.h>
int gl_bound_buffer(GLenum target, GLuint *name);	// 0: not a target we follow, ask GL
void gl_buffer_info(GLenum target, GLint *size, GLint *flush);
void gl_buffers_deleted(GLsizei n, const GLuint *names);
void gl_buffers_new_context(void *c, int shared);
