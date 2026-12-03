// SPDX-License-Identifier: GPL-2.0
/* capt: captura N cuadros del CSI y guarda el último (todos los planos) en un archivo.
 * uso: capt /dev/videoX YUYV|YU12|NM12 ancho alto N salida */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <linux/videodev2.h>

int main(int argc, char **argv)
{
	enum v4l2_buf_type t = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
	struct v4l2_format f = { .type = t };
	struct v4l2_requestbuffers rb = { .count = 3, .type = t, .memory = V4L2_MEMORY_MMAP };
	void *mem[3][3]; unsigned len[3][3];
	int fd, i, p, n, np;
	u_int32_t fcc;

	if (argc < 7) { fprintf(stderr, "uso: capt dev FMT w h N out\n"); return 1; }
	fcc = v4l2_fourcc(argv[2][0], argv[2][1], argv[2][2], argv[2][3]);
	fd = open(argv[1], O_RDWR);
	if (fd < 0) { perror("open"); return 1; }
	f.fmt.pix_mp.width = atoi(argv[3]);
	f.fmt.pix_mp.height = atoi(argv[4]);
	f.fmt.pix_mp.pixelformat = fcc;
	if (ioctl(fd, VIDIOC_S_FMT, &f) < 0) { perror("S_FMT"); return 1; }
	np = f.fmt.pix_mp.num_planes;
	fprintf(stderr, "fmt %.4s %ux%u planos %d\n", (char *)&f.fmt.pix_mp.pixelformat,
		f.fmt.pix_mp.width, f.fmt.pix_mp.height, np);
	if (ioctl(fd, VIDIOC_REQBUFS, &rb) < 0) { perror("REQBUFS"); return 1; }
	for (i = 0; i < 3; i++) {
		struct v4l2_plane pl[3];
		struct v4l2_buffer b = { .type = t, .memory = V4L2_MEMORY_MMAP, .index = i, .m.planes = pl, .length = np };
		ioctl(fd, VIDIOC_QUERYBUF, &b);
		for (p = 0; p < np; p++) {
			len[i][p] = pl[p].length;
			mem[i][p] = mmap(NULL, pl[p].length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, pl[p].m.mem_offset);
			memset(mem[i][p], 0xAA, pl[p].length);	/* patrón: detecta si el DMA escribe */
		}
		ioctl(fd, VIDIOC_QBUF, &b);
	}
	if (ioctl(fd, VIDIOC_STREAMON, &t) < 0) { perror("STREAMON"); return 1; }
	for (n = 0; n < atoi(argv[5]); n++) {
		struct v4l2_plane pl[3];
		struct v4l2_buffer b = { .type = t, .memory = V4L2_MEMORY_MMAP, .m.planes = pl, .length = np };
		struct pollfd pf = { .fd = fd, .events = POLLIN };
		if (poll(&pf, 1, 3000) <= 0) { fprintf(stderr, "timeout cuadro %d\n", n); break; }
		if (ioctl(fd, VIDIOC_DQBUF, &b) < 0) { perror("DQBUF"); break; }
		if (n == atoi(argv[5]) - 1) {
			FILE *o = fopen(argv[6], "wb");
			for (p = 0; p < np; p++) fwrite(mem[b.index][p], 1, len[b.index][p], o);
			fclose(o);
			fprintf(stderr, "cuadro %d seq %u guardado\n", n, b.sequence);
		} else {
			for (p = 0; p < np; p++) memset(mem[b.index][p], 0xAA, len[b.index][p]);
			ioctl(fd, VIDIOC_QBUF, &b);
		}
	}
	ioctl(fd, VIDIOC_STREAMOFF, &t);
	return 0;
}
