// The program's checks of its own code signature. Some programs repeat them while they run
// (DXHR does so every minute, on its main thread), and each one reads and hashes the whole
// executable. A check that passed is not done again while the caller waits, if none of the
// program's files has changed since: the caller gets the pass at once, and the real check
// runs on another thread. If that one fails, the pass is forgotten, so the next call does
// the real check and returns its answer. Only passes are remembered, each for one
// requirement and one set of flags.
// MAC32_CODE_CHECKS=0 does every check while the caller waits.
#import <Foundation/Foundation.h>
#import <Security/Security.h>
#include <CommonCrypto/CommonDigest.h>
#include <fts.h>
#include <limits.h>
#include <sys/stat.h>
#include "mac32.h"

// What identifies the state of every file in the program's bundle (or of its executable).
// The change time cannot be set by a program, so a file that was written to always differs.
// nil if it is not certain: something could not be read, or a link leads out of the bundle.
static NSData *files_state(NSURL *url)
{
	char root[PATH_MAX], target[PATH_MAX];
	if (!realpath(url.fileSystemRepresentation, root)) return nil;
	char *paths[] = { root, NULL };
	FTS *tree = fts_open(paths, FTS_PHYSICAL | FTS_NOCHDIR, NULL);
	if (!tree) return nil;
	CC_SHA256_CTX hash;
	CC_SHA256_Init(&hash);
	size_t n = strlen(root);
	BOOL certain = YES;
	FTSENT *e;
	while (certain && (errno = 0, e = fts_read(tree))) {
		if (e->fts_info == FTS_DP) continue;
		if (e->fts_info == FTS_ERR || e->fts_info == FTS_DNR || e->fts_info == FTS_NS) { certain = NO; break; }
		if (e->fts_info == FTS_SL || e->fts_info == FTS_SLNONE)
			certain = realpath(e->fts_path, target) && !strncmp(target, root, n) && (!target[n] || target[n] == '/');
		struct stat *s = e->fts_statp;
		int64_t v[] = { s->st_dev, (int64_t)s->st_ino, s->st_mode, s->st_size, s->st_mtimespec.tv_sec,
			s->st_mtimespec.tv_nsec, s->st_ctimespec.tv_sec, s->st_ctimespec.tv_nsec };
		CC_SHA256_Update(&hash, e->fts_path, (CC_LONG)e->fts_pathlen + 1);
		CC_SHA256_Update(&hash, v, sizeof v);
	}
	if (errno) certain = NO;
	fts_close(tree);
	NSMutableData *state = [NSMutableData dataWithLength:CC_SHA256_DIGEST_LENGTH];
	CC_SHA256_Final(state.mutableBytes, &hash);
	return certain ? state : nil;
}

static BOOL reuse_allowed(void)
{
	static dispatch_once_t once;
	static BOOL on;
	dispatch_once(&once, ^{ const char *e = getenv("MAC32_CODE_CHECKS"); on = !e || strcmp(e, "0"); });
	return on;
}

// The real check, from a new object: Security remembers the answer in the object.
static OSStatus check_again(NSURL *url, SecCSFlags flags, SecRequirementRef requirement)
{
	SecStaticCodeRef code = NULL;
	OSStatus status = SecStaticCodeCreateWithPath((__bridge CFURLRef)url, kSecCSDefaultFlags, &code);
	if (!status) status = SecStaticCodeCheckValidity(code, flags, requirement);
	if (code) CFRelease(code);
	return status;
}

OSStatus program_code_check(SecStaticCodeRef code, SecCSFlags flags, SecRequirementRef requirement)
{
	static NSMutableDictionary<NSArray *, NSData *> *passed;	// what was checked -> the files' state then
	static NSMutableSet<NSArray *> *running;
	static dispatch_once_t once;
	dispatch_once(&once, ^{ passed = [NSMutableDictionary new]; running = [NSMutableSet new]; });
	@autoreleasepool {
		CFURLRef path = NULL;
		CFDataRef rule = NULL;
		NSURL *url = nil;
		NSArray *what = nil;
		if (reuse_allowed() && !SecCodeCopyPath(code, kSecCSDefaultFlags, &path) && path &&
			(!requirement || (!SecRequirementCopyData(requirement, kSecCSDefaultFlags, &rule) && rule))) {
			url = [(__bridge NSURL *)path absoluteURL];
			what = @[ url, @(flags), rule ? (__bridge NSData *)rule : (id)[NSNull null] ];
		}
		if (path) CFRelease(path);
		if (rule) CFRelease(rule);
		// taken before the check, so a change during the check is noticed afterwards
		NSData *state = what ? files_state(url) : nil;
		BOOL known = NO, start = NO;
		if (state) @synchronized (passed) {
			known = [passed[what] isEqual:state];
			if (known && ![running containsObject:what]) { [running addObject:what]; start = YES; }
		}
		if (!known) {
			OSStatus status = SecStaticCodeCheckValidity(code, flags, requirement);
			if (state) @synchronized (passed) { passed[what] = status ? nil : state; }
			return status;
		}
		LOG("code signing: the files are unchanged since a check that passed\n");
		if (start) {
			if (requirement) CFRetain(requirement);
			dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
				@autoreleasepool {
					OSStatus status = check_again(url, flags, requirement);
					if (requirement) CFRelease(requirement);
					@synchronized (passed) {
						if (status) [passed removeObjectForKey:what];
						[running removeObject:what];
					}
					LOG("code signing: the check on another thread gave %d\n", (int)status);
				}
			});
		}
		return errSecSuccess;
	}
}
