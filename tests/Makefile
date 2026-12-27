# Test programs: each .c file here is a small 32-bit program that calls one
# API and checks the result. Exit status 0 is a pass. They need no game files.
#   make test            (from the top folder) builds and runs them all
#   make -C tests run T=smoke           runs one
include ../guest/link32.mk
CFLAGS = -target i386-apple-macos10.9 -O1 -Wall -fno-builtin -fno-stack-protector \
         -nostdlib -Wl,-w -Wl,-undefined,dynamic_lookup $(LINK32)
ENGINE = ../Mac32.app/Contents/MacOS/mac32
T ?= $(patsubst %.c,%,$(wildcard *.c))
BIN = $(T:%=build/%)

all: $(BIN)

build/%: %.c ../guest/libSystem.$(STUB) | build
	$(CC) $(CFLAGS) $< ../guest/libSystem.$(STUB) -o $@

build:
	mkdir -p build

# each program's output goes to build/<name>.log
run: all
	@fail=0; for t in $(T); do \
		"$(ENGINE)" build/$$t > build/$$t.log 2>&1; s=$$?; \
		if [ $$s = 0 ]; then echo "pass  $$t"; \
		else echo "FAIL  $$t (status $$s, see tests/build/$$t.log)"; fail=1; fi; \
	done; \
	for t in gl_buffer_state gl_buffer_identity; do \
		if [ -x build/$$t ]; then \
			if MAC32_GL_BUFFERS=check "$(ENGINE)" build/$$t > build/$$t.check.log 2>&1; then echo "pass  $$t (checked against GL)"; \
			else echo "FAIL  $$t (checked against GL)"; fail=1; fi; \
		fi; \
	done; \
	if [ -x build/callback_errno ]; then \
		if MAC32_HOST_SORT=1 "$(ENGINE)" build/callback_errno > build/callback_errno.host.log 2>&1; then echo "pass  callback_errno (MAC32_HOST_SORT=1)"; \
		else echo "FAIL  callback_errno (MAC32_HOST_SORT=1)"; fail=1; fi; \
	fi; \
	if [ -x build/gl_texture_upload ]; then \
		for m in 1 0; do \
			MAC32_GL_UPLOADS=$$m "$(ENGINE)" -v build/gl_texture_upload > build/gl_texture_upload.$$m.log 2>&1; s=$$?; \
			n=$$(grep -c "texture uploads go through" build/gl_texture_upload.$$m.log); \
			r=$$(grep -c "row length below the width" build/gl_texture_upload.$$m.log); \
			if [ $$s = 0 ] && [ $$n = $$((m * 3)) ] && [ $$r = $$m ]; then echo "pass  gl_texture_upload (MAC32_GL_UPLOADS=$$m)"; \
			else echo "FAIL  gl_texture_upload (MAC32_GL_UPLOADS=$$m: status $$s, $$n contexts with a buffer, $$r notes of short rows)"; fail=1; fi; \
		done; \
	fi; \
	for m in 0 1; do \
		if [ -x build/call_queue ]; then \
			if MAC32_GL_QUEUE=$$m "$(ENGINE)" build/call_queue > build/call_queue.$$m.log 2>&1; then echo "pass  call_queue (MAC32_GL_QUEUE=$$m)"; \
			else echo "FAIL  call_queue (MAC32_GL_QUEUE=$$m)"; fail=1; fi; \
		fi; \
	done; \
	if [ -x build/gl_program_params ]; then \
		for m in 1 0 check; do \
			MAC32_GL_PARAMS=$$m "$(ENGINE)" -v build/gl_program_params > build/gl_program_params.$$m.log 2>&1; s=$$?; \
			n=$$(grep -c "only the changed ones go to OpenGL" build/gl_program_params.$$m.log); \
			w=1; [ $$m = 0 ] && w=0; \
			if [ $$s = 0 ] && [ $$n = $$w ]; then echo "pass  gl_program_params (MAC32_GL_PARAMS=$$m)"; \
			else echo "FAIL  gl_program_params (MAC32_GL_PARAMS=$$m: status $$s)"; fail=1; fi; \
		done; \
	fi; \
	if [ -x build/code_check_reuse ]; then \
		$(MAKE) -s build/CodeCheck.app || fail=1; \
		for m in 1 0; do \
			MAC32_CODE_CHECKS=$$m "$(ENGINE)" -v "$$PWD/build/CodeCheck.app" > build/code_check_bundle.$$m.log 2>&1; s=$$?; \
			n=$$(grep -c "unchanged since a check that passed" build/code_check_bundle.$$m.log); \
			if [ $$s = 0 ] && [ $$n = $$((m * 5)) ]; then echo "pass  code_check_reuse (signed bundle, MAC32_CODE_CHECKS=$$m)"; \
			else echo "FAIL  code_check_reuse (signed bundle, MAC32_CODE_CHECKS=$$m: status $$s, $$n passes reused)"; fail=1; fi; \
		done; \
	fi; exit $$fail

# a signed bundle around code_check_reuse, with one signed resource
build/CodeCheck.app: build/code_check_reuse
	rm -rf $@; mkdir -p $@/Contents/MacOS $@/Contents/Resources
	cp $< $@/Contents/MacOS/CodeCheck; printf good > $@/Contents/Resources/data.txt
	printf "%s" "<?xml version=\"1.0\"?><plist version=\"1.0\"><dict><key>CFBundleExecutable</key><string>CodeCheck</string><key>CFBundleIdentifier</key><string>mac32.test.codecheck</string><key>CFBundlePackageType</key><string>APPL</string></dict></plist>" > $@/Contents/Info.plist
	codesign -s - --force $@

clean:
	rm -rf build

.PHONY: all run clean
