// SPDX-License-Identifier: GPL-2.0
/*
 * mic-bridge: copia el audio del micrófono de la placa (códec A10) a la
 * tarjeta de audio del gadget USB (UAC2), que el host ve como micrófono.
 *
 * uso: mic-bridge [-r rate] [-c canales]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sys/ioctl.h>
#include <sound/asound.h>
#include <tinyalsa/asoundlib.h>

/*
 * pcm_readi/pcm_writei de tinyalsa 2.0.0 dejan de transferir tras la primera
 * llamada en este sistema; se usan los ioctl de ALSA directamente.
 * Devuelve cuadros transferidos o -1 (con recuperación de xrun).
 */
static int xfer(struct pcm *p, void *buf, unsigned frames, int write)
{
	struct snd_xferi x = { .buf = buf, .frames = frames };
	int fd = pcm_get_file_descriptor(p);

	if (ioctl(fd, write ? SNDRV_PCM_IOCTL_WRITEI_FRAMES : SNDRV_PCM_IOCTL_READI_FRAMES, &x) == 0)
		return x.result;
	if (errno == EPIPE || errno == ESTRPIPE) {	/* xrun: preparar y seguir */
		ioctl(fd, SNDRV_PCM_IOCTL_PREPARE);
		if (!write)
			ioctl(fd, SNDRV_PCM_IOCTL_START);
		return 0;
	}
	return -1;
}

static int find_card(const char *want)
{
	char line[256];
	FILE *f = fopen("/proc/asound/cards", "r");
	int card = -1;

	if (!f)
		return -1;
	while (fgets(line, sizeof(line), f))
		if (strstr(line, want)) {
			card = atoi(line);
			break;
		}
	fclose(f);
	return card;
}

int main(int argc, char **argv)
{
	struct pcm_config cfg = {
		.channels = 2, .rate = 48000, .period_size = 512,
		.period_count = 4, .format = PCM_FORMAT_S16_LE,
	};
	struct pcm *in = NULL, *out = NULL;
	int opt, cin, cout, r, w, verbose = 0;
	unsigned n = 0;
	unsigned frames;
	char *buf;

	while ((opt = getopt(argc, argv, "r:c:v")) != -1) {
		if (opt == 'v') verbose = 1;
		if (opt == 'r') cfg.rate = atoi(optarg);
		if (opt == 'c') cfg.channels = atoi(optarg);
	}
	cin = find_card("sun4i");
	cout = find_card("UAC2");
	if (cin < 0 || cout < 0) {
		fprintf(stderr, "tarjetas: códec=%d gadget=%d\n", cin, cout);
		return 1;
	}
	frames = cfg.period_size;
	buf = malloc(frames * cfg.channels * 2);

	for (;;) {
		if (!in) {
			in = pcm_open(cin, 0, PCM_IN, &cfg);
			if (!pcm_is_ready(in)) {
				fprintf(stderr, "captura: %s\n", pcm_get_error(in));
				pcm_close(in); in = NULL; sleep(2); continue;
			}
			ioctl(pcm_get_file_descriptor(in), SNDRV_PCM_IOCTL_PREPARE);
		}
		if (!out) {
			out = pcm_open(cout, 0, PCM_OUT, &cfg);
			if (!pcm_is_ready(out)) {
				fprintf(stderr, "gadget: %s\n", pcm_get_error(out));
				pcm_close(out); out = NULL; sleep(2); continue;
			}
			ioctl(pcm_get_file_descriptor(out), SNDRV_PCM_IOCTL_PREPARE);
			fprintf(stderr, "mic-bridge: card%d -> card%d %u Hz %u ch\n",
				cin, cout, cfg.rate, cfg.channels);
		}
		r = xfer(in, buf, frames, 0);
		if (r < 0) {
			if (verbose) fprintf(stderr, "readi: %d errno %d %s\n", r, errno, strerror(errno));
			pcm_close(in); in = NULL; continue;
		}
		w = xfer(out, buf, frames, 1);
		if (w < 0) {
			if (verbose) fprintf(stderr, "writei: %d errno %d %s\n", w, errno, strerror(errno));
			pcm_close(out); out = NULL; usleep(100000);
		}
		if (verbose && ++n % 100 == 0)
			fprintf(stderr, "%u periodos (r=%d w=%d)\n", n, r, w);
	}
}
