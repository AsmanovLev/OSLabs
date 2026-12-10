#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>

#define EVENTS 5
#define DELAY_S 1

typedef struct event {
	unsigned id;
	void *data;
	const char *text;
} event_t;

typedef struct {
	pthread_mutex_t mtx;
	pthread_cond_t cv;
	event_t *event;
	unsigned produced;
	unsigned consumed;
	int stopping;
} monitor_t;

static void on_signal(int sig)
{
	(void)sig;
	_exit(130);
}

static double cpu_seconds(void)
{
	struct rusage ru;

	if (getrusage(RUSAGE_SELF, &ru) == -1)
		return 0.0;
	return (double)ru.ru_utime.tv_sec + (double)ru.ru_stime.tv_sec +
	       ((double)ru.ru_utime.tv_usec + (double)ru.ru_stime.tv_usec) / 1e6;
}

static void *supplier_main(void *arg)
{
	monitor_t *m = arg;

	for (unsigned i = 1; i <= EVENTS; i++) {
		struct timespec delay = { DELAY_S, 0 };
		event_t *e;
		int data[4] = { (int)i, (int)i * 2, (int)i * 3, (int)i * 4 };

		while (nanosleep(&delay, &delay) == -1 && errno == EINTR)
			;

		e = malloc(sizeof(*e));
		if (!e)
			break;
		e->id = i;
		e->data = data;
		e->text = "событие";

		pthread_mutex_lock(&m->mtx);
		while (m->event != NULL && !m->stopping)
			pthread_cond_wait(&m->cv, &m->mtx);
		if (m->stopping) {
			pthread_mutex_unlock(&m->mtx);
			free(e);
			break;
		}
		m->event = e;
		m->produced++;
		printf("поставщик:   событие %u отправлено\n", e->id);
		fflush(stdout);
		pthread_cond_broadcast(&m->cv);

		while (m->consumed < m->produced)
			pthread_cond_wait(&m->cv, &m->mtx);
		pthread_mutex_unlock(&m->mtx);
		free(e);
	}
	return NULL;
}

static void *consumer_main(void *arg)
{
	monitor_t *m = arg;

	pthread_mutex_lock(&m->mtx);
	for (;;) {
		event_t *e;
		int *data;

		while (m->event == NULL && !m->stopping)
			pthread_cond_wait(&m->cv, &m->mtx);
		if (m->event == NULL)
			break;

		e = m->event;
		m->event = NULL;
		pthread_mutex_unlock(&m->mtx);

		data = e->data;
		printf("потребитель: событие %u обработано (%s, сумма %d)\n",
		       e->id, e->text, data[0] + data[1] + data[2] + data[3]);
		fflush(stdout);

		pthread_mutex_lock(&m->mtx);
		m->consumed++;
		pthread_cond_broadcast(&m->cv);
	}
	pthread_mutex_unlock(&m->mtx);
	return NULL;
}

int main(void)
{
	monitor_t m = { .event = NULL, .produced = 0, .consumed = 0, .stopping = 0 };
	pthread_t supplier, consumer;
	double before, after;

	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);

	pthread_mutex_init(&m.mtx, NULL);
	pthread_cond_init(&m.cv, NULL);

	before = cpu_seconds();
	if (pthread_create(&consumer, NULL, consumer_main, &m) != 0) {
		perror("pthread_create");
		pthread_cond_destroy(&m.cv);
		pthread_mutex_destroy(&m.mtx);
		return EXIT_FAILURE;
	}
	if (pthread_create(&supplier, NULL, supplier_main, &m) != 0) {
		perror("pthread_create");
		pthread_mutex_lock(&m.mtx);
		m.stopping = 1;
		pthread_cond_broadcast(&m.cv);
		pthread_mutex_unlock(&m.mtx);
		pthread_join(consumer, NULL);
		pthread_cond_destroy(&m.cv);
		pthread_mutex_destroy(&m.mtx);
		return EXIT_FAILURE;
	}

	pthread_mutex_lock(&m.mtx);
	while (m.consumed < EVENTS && !m.stopping)
		pthread_cond_wait(&m.cv, &m.mtx);
	m.stopping = 1;
	pthread_cond_broadcast(&m.cv);
	pthread_mutex_unlock(&m.mtx);

	pthread_join(supplier, NULL);
	pthread_join(consumer, NULL);
	after = cpu_seconds();

	printf("итог: отправлено %u, обработано %u\n", m.produced, m.consumed);
	printf("CPU процесса за %.0f с ожидания: %.6f с\n",
	       (double)EVENTS * DELAY_S, after - before);

	pthread_cond_destroy(&m.cv);
	pthread_mutex_destroy(&m.mtx);
	return (m.produced == EVENTS && m.consumed == EVENTS) ? EXIT_SUCCESS : EXIT_FAILURE;
}
