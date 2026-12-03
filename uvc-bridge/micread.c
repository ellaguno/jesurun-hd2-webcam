// Prueba: lee del códec y mide el ritmo real de pcm_readi
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <string.h>
#include <errno.h>
#include <sys/ioctl.h>
#include <sound/asound.h>
static void st(const char*tag){char l[128];FILE*f=fopen("/proc/asound/card0/pcm0c/sub0/status","r");printf("  [%s]",tag);while(f&&fgets(l,sizeof l,f)){if(!strncmp(l,"state",5)||!strncmp(l,"hw_ptr",6)||!strncmp(l,"appl_ptr",8)||!strncmp(l,"avail ",6)){l[strcspn(l,"\n")]=0;printf(" %s",l);}}if(f)fclose(f);printf("\n");}
#include <tinyalsa/asoundlib.h>
static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec+t.tv_nsec/1e9;}
int main(void){
	struct pcm_config c={.channels=2,.rate=48000,.period_size=1024,.period_count=4,.format=PCM_FORMAT_S16_LE};
	struct pcm *in=pcm_open(0,0,PCM_IN,&c); short *b=malloc(1024*4); int i,r,neg=0; double t0;
	if(!pcm_is_ready(in)){printf("abrir: %s\n",pcm_get_error(in));return 1;}
	printf("buffer %u periodo %u\n",pcm_get_buffer_size(in),c.period_size);
	t0=now();
	for(i=0;i<100;i++){ r=pcm_readi(in,b,1024); if(r<0){neg++; if(neg<4) printf("readi=%d err=%s\n",r,pcm_get_error(in));}
		if(i<6||i==99){ printf("i=%d r=%d t=%.3f muestra=%d,%d\n",i,r,now()-t0,b[0],b[1]); st("tras leer");} }
	{ int fd=pcm_get_file_descriptor(in),k; struct snd_xferi x;
	  for(k=0;k<5;k++){ x.buf=b; x.frames=1024; x.result=-12345; double t1=now();
	    int rr=ioctl(fd,SNDRV_PCM_IOCTL_READI_FRAMES,&x);
	    printf("ioctl directo: ret=%d errno=%d(%s) result=%ld t=%.3f ms muestra=%d\n",rr,errno,strerror(errno),(long)x.result,(now()-t1)*1000,b[0]); st("ioctl"); } }
	printf("100 lecturas de 1024 cuadros: %.2f s (tiempo real: 2.13 s), errores %d\n",now()-t0,neg);
	return 0;}
