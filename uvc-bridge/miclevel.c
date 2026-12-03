// Medidor de nivel del micrófono en la cámara: ganancia máxima, nivel cada 0.5 s
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sound/asound.h>
#include <tinyalsa/asoundlib.h>
int main(int argc,char**argv){
	int secs=argc>1?atoi(argv[1]):15, adcis=argc>2?atoi(argv[2]):2, i,k;
	struct pcm_config c={.channels=2,.rate=48000,.period_size=1200,.period_count=4,.format=PCM_FORMAT_S16_LE};
	struct pcm *in=pcm_open(0,0,PCM_IN,&c); short b[24000*2];
	if(!pcm_is_ready(in)){printf("abrir: %s\n",pcm_get_error(in));return 1;}
	int fd=pcm_get_file_descriptor(in); ioctl(fd,SNDRV_PCM_IOCTL_PREPARE); ioctl(fd,SNDRV_PCM_IOCTL_START);
	int mf=open("/dev/mem",O_RDWR|O_SYNC); volatile unsigned *r=mmap(0,4096,PROT_READ|PROT_WRITE,MAP_SHARED,mf,0x01C22000);
	volatile unsigned *actl=&r[0xC28/4]; usleep(100000);
	unsigned v=*actl; v|=(1u<<29)|(1u<<27); v=(v&~((3u<<25)|(7u<<20)|(7u<<17)))|(3u<<25)|(7u<<20)|((unsigned)adcis<<17); *actl=v;
	printf("ADC_ACTL=0x%08x (PREG1=3 VADCG=7 ADCIS=%d)\n",*actl,adcis); fflush(stdout);
	for(i=0;i<secs*2;i++){
		struct snd_xferi x={.buf=b,.frames=24000}; int got=0; double s=0,s2=0; int mx=0;
		while(got<24000){x.buf=b+got*2;x.frames=24000-got;if(ioctl(fd,SNDRV_PCM_IOCTL_READI_FRAMES,&x)<0){ioctl(fd,SNDRV_PCM_IOCTL_PREPARE);ioctl(fd,SNDRV_PCM_IOCTL_START);continue;}got+=x.result;}
		for(k=0;k<24000;k++){s+=b[2*k];s2+=(double)b[2*k]*b[2*k];}
		double m=s/24000, sd=sqrt(s2/24000-m*m); for(k=0;k<24000;k++){int d=abs(b[2*k]-(int)m); if(d>mx)mx=d;}
		int bar=(int)(log10(sd+1)*12); printf("%5.1fs nivel %7.1f pico %6d |",i*0.5,sd,mx); for(k=0;k<bar&&k<60;k++)putchar('#'); printf("\n"); fflush(stdout);
	}
	return 0;}
