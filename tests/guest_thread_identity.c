// pthread_self, pthread_equal and thread keys, which run as 32-bit code
// (guest/rtfast.c) unless MAC32_HOSTCALLS=1: values are per thread, a new key
// reads NULL in every thread (also one reused after a delete), and keys past
// the thread block's slots (the host range) work the same way.
#include <pthread.h>

static pthread_key_t k1, k2;
static pthread_t main_thread;
static volatile int result;

static void *worker(void *arg)
{
	int id = (int)(long)arg;
	if (pthread_equal(pthread_self(), main_thread)) { result = 20 + id; return 0; }
	if (!pthread_equal(pthread_self(), pthread_self())) { result = 30 + id; return 0; }
	if (pthread_getspecific(k1) || pthread_getspecific(k2)) { result = 40 + id; return 0; }	// new thread: NULL
	pthread_setspecific(k1, arg);
	pthread_setspecific(k2, (void *)(long)(id + 100));
	for (int i = 0; i < 1000; i++)
		if (pthread_getspecific(k1) != arg || pthread_getspecific(k2) != (void *)(long)(id + 100)) { result = 50 + id; return 0; }
	return pthread_self();
}

int main(void)
{
	main_thread = pthread_self();
	if (!main_thread || !pthread_equal(main_thread, pthread_self()) || pthread_equal(main_thread, 0)) return 1;
	if (pthread_key_create(&k1, 0) || pthread_key_create(&k2, 0) || k1 == k2) return 2;
	if (pthread_getspecific(k1)) return 3;
	pthread_setspecific(k1, (void *)7);
	pthread_t t[2];
	void *ret[2];
	for (int i = 0; i < 2; i++) if (pthread_create(&t[i], 0, worker, (void *)(long)(i + 1))) return 4;
	for (int i = 0; i < 2; i++) if (pthread_join(t[i], &ret[i])) return 5;
	if (result) return result;
	if (!pthread_equal((pthread_t)ret[0], t[0]) || pthread_equal(t[0], t[1])) return 6;
	if (pthread_getspecific(k1) != (void *)7 || pthread_getspecific(k2)) return 7;	// the workers' values stay theirs

	// a deleted key, made again, reads NULL here too
	if (pthread_key_delete(k1)) return 8;
	pthread_key_t k3;
	if (pthread_key_create(&k3, 0) || pthread_getspecific(k3)) return 9;

	// past the slots in the thread block: host keys
	pthread_key_t many[300];
	int n = 0;
	for (; n < 300; n++) if (pthread_key_create(&many[n], 0)) break;
	if (n < 280) return 10;
	for (int i = 0; i < n; i++) pthread_setspecific(many[i], (void *)(long)(i + 1));
	for (int i = 0; i < n; i++) if (pthread_getspecific(many[i]) != (void *)(long)(i + 1)) return 11;
	for (int i = 0; i < n; i++) if (pthread_key_delete(many[i])) return 12;
	return 0;
}
