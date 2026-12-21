// SPDX-License-Identifier: GPL-2.0-only
/* Run the Route-B addAndGetFrameTimestamps body with host test doubles. */
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <string.h>

/* Preserve the relative distances to all four PLT entries. */
asm(".text\n"
    ".balign 4\n"
    ".global frame\n"
    "frame:\n"
    ".incbin \"display.so\", 0x1b264, 0x78\n"
    ".org frame + 0x1f1a0 - 0x1b264\n"
    "b pthread_mutex_lock\n"
    ".org frame + 0x1f1b8 - 0x1b264\n"
    "b pthread_mutex_unlock\n"
    ".org frame + 0x1f3e0 - 0x1b264\n"
    "b add_queue\n"
    ".org frame + 0x1f3f8 - 0x1b264\n"
    "b get_delta\n");

extern void frame(void *self, uint64_t *entry, unsigned *delta);
static _Alignas(16) unsigned char object[0x640];
static pthread_mutex_t *listener = (void *)(object + 0x30);
static pthread_mutex_t *texture = (void *)(object + 0x80);
static pthread_mutex_t angle = PTHREAD_MUTEX_INITIALIZER;
static pthread_barrier_t gate;
static unsigned count;
enum { ROUNDS = 10000 };

void add_queue(void *history, uint64_t *entry)
{
	uint64_t number;

	memcpy(&number, object + 0x128, sizeof(number));
	assert(history == object + 0x578 && *entry == number);
	count++;
}

void get_delta(void *history, unsigned *delta)
{
	assert(history == object + 0x578 && object[0x618] == 1);
	*delta = count;
}

static void *render(void *unused)
{
	for (int i = 0; i < ROUNDS; i++) {
		pthread_mutex_lock(texture);
		pthread_barrier_wait(&gate);
		pthread_mutex_lock(&angle);
		pthread_mutex_unlock(&angle);
		pthread_mutex_unlock(texture);
		pthread_barrier_wait(&gate);
	}
	return NULL;
}

int main(void)
{
	pthread_t thread;

	assert(!pthread_mutex_init(texture, NULL));
	assert(!pthread_mutex_init(listener, NULL));
	assert(!pthread_barrier_init(&gate, NULL, 2));
	assert(!pthread_create(&thread, NULL, render, NULL));
	for (uint64_t i = 1; i <= ROUNDS; i++) {
		unsigned delta = 0;

		pthread_mutex_lock(&angle);
		/* Both threads own their first lock before either can proceed. */
		pthread_barrier_wait(&gate);
		frame(object, &i, &delta);
		assert(delta == i);
		pthread_mutex_unlock(&angle);
		pthread_barrier_wait(&gate);
	}
	assert(!pthread_join(thread, NULL));
	assert(!pthread_mutex_trylock(listener));
	pthread_mutex_unlock(listener);
	return 0;
}
