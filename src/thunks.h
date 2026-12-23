#pragma once
#include "mac32.h"

#define MAX_HFN 16384

struct hfn {
	const char *name;
	char kind;		// G generic, R raw, D data, M missing, C closure
	void *fn;
	const char *sig;
	uint32_t size;		// D: bytes of guest data
	void (*init)(g32 addr);	// D: fill the data
	const void *ctx;	// C: closure data for fn(h, args, r)
	g32 addr;		// stub or data address once bound
	uint32_t idx;
	uint8_t gl;		// an OpenGL/GLU call: needs a current context
	uint8_t fast;		// G: only 32-bit integer and pointer arguments (fast_n of them), set when bound
	uint8_t fast_n;
	uint8_t fast_sext;	// G: bit k set when argument k is sign-extended (i)
	uint8_t fast_obj;	// G: bit k set when argument k is a host object handle (o)
	char fast_ret;		// G: the return code (v, i, u, p, b)
	uint8_t string;		// what it does to strings (string_call in src/thunks.c)
};

#define G(n, f, s) { .name = n, .kind = 'G', .fn = (void *)(f), .sig = s }
#define R(n, f)    { .name = n, .kind = 'R', .fn = (void *)(f) }
#define D(n, sz, i) { .name = n, .kind = 'D', .size = sz, .init = i }

// Calls that wait in 32-bit code for the thread's next host call (guest/rtfast.c has the same layout)
struct call_queue { uint32_t used, at, running, pad, w[2044]; };
extern unsigned long queue_offset;		// of the thread's slot that has its queue (src/pthread.c)
void run_queue(struct call_queue *q);
static inline struct call_queue *waiting_calls(void)
{
	struct call_queue *q;
	__asm__ volatile("movq %%gs:(%1), %0" : "=r"(q) : "r"(queue_offset) : "memory");
	return q && q->used != q->at ? q : NULL;
}

void thunk_register(struct hfn *list, size_t n);
void gl_note_context(void *cgl);		// remember the context the program made current
g32 hfn_stub(struct hfn *f);				// a stub for a dynamically made entry
#define REGISTER(list) thunk_register(list, sizeof list / sizeof list[0])

void thunks_libc_init(void);
void thunks_pthread_init(void);
void thunks_cxx_init(void);
void thunks_libc2_init(void);
void thunks_objc_init(void);
void thunks_apple_init(void);
void thunks_gl_init(void);
void thunks_libc3_init(void);
void thunks_ats_init(void);
void thunks_steam_init(void);
void thunks_zlib_init(void);
void thunks_audio_init(void);
void thunks_sndmgr_init(void);
void thunks_openal_init(void);
void thunks_legacy_crypto_init(void);
void thunks_cf_streams_init(void);
void thunks_carbon_menus_init(void);
void thunks_carbon_windows_init(void);
void thunks_avmedia_init(void);
void thunks_file_manager_init(void);
void thunks_apple_events_init(void);
void thunks_carbon_alerts_init(void);
void thunks_opencl_init(void);
void thunks_apple2_init(void);
void thunks_legacy_init(void);
void thunks_cg_init(void);
void thunks_cf_init(void);
void thunks_carbon_init(void);
void thunks_qd_init(void);
void thunks_qt_init(void);

// raw thunk helpers
#define A(i) (args[i])
#define RET(v) (r->rax = (uint32_t)(v))
#define RET64(v) (r->rax = (uint64_t)(v))

// guest printf engine (format.c): format with i386 varargs at ap
char *gvformat(const char *fmt, const uint32_t *ap, int *len);
char *gvformat_objc(const char *fmt, const uint32_t *ap, int *len, const char *(*obj)(g32));

// guest FILE objects (libc.c)
FILE *gfile_host(g32 gf);
g32 gfile_new(FILE *h);
