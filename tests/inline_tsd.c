// By PipeKnight (GPL-3.0-or-later), from the mac-game-compatibility tests.
// Old i386 clients use both pthread calls and Darwin's inline %gs access.
// Check the key range before writing, including on an unmodified runtime.
#include <pthread.h>
#include <stdio.h>

static pthread_key_t key;
static int main_value, worker_value;

static void *read_inline(void)
{
    void *p;
    __asm__ volatile ("movl %%gs:(,%1,4), %0" : "=r"(p) : "r"(key) : "memory");
    return p;
}

static void *worker(void *unused)
{
    if (read_inline() || pthread_getspecific(key)) return &main_value;
    __asm__ volatile ("movl %0, %%gs:(,%1,4)" :: "r"(&worker_value), "r"(key) : "memory");
    if (pthread_getspecific(key) != &worker_value || !pthread_self()) return &main_value;
    return NULL;
}

int main(void)
{
    if (pthread_key_create(&key, NULL)) return 1;
    if (key < 512 || (key & 1)) return 2;
    pthread_t me = pthread_self();
    if (pthread_setspecific(key, &main_value) || read_inline() != &main_value) return 3;
    for (int i = 0; i < 32; ++i) {
        pthread_t thread;
        void *result;
        if (pthread_create(&thread, NULL, worker, NULL) ||
            pthread_join(thread, &result) || result) return 4;
        if (read_inline() != &main_value || !pthread_equal(me, pthread_self())) return 5;
    }
    if (pthread_key_delete(key)) return 6;
    puts("i386 inline TSD and pthread API agree across 32 worker lifetimes");
    return 0;
}
