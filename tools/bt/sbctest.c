#include <stdio.h>
#include <math.h>
#include <stdint.h>
#include "sbc/sbc.h"
int main(){ sbc_t s; sbc_init(&s,0); s.frequency=SBC_FREQ_44100; s.blocks=SBC_BLK_16; s.subbands=SBC_SB_8; s.mode=SBC_MODE_STEREO; s.allocation=SBC_AM_LOUDNESS; s.bitpool=32; s.endian=SBC_LE;
 int16_t pcm[1024]; for(int i=0;i<512;i++){ pcm[2*i]=pcm[2*i+1]=(int16_t)(8000*sin(i*0.1)); }
 uint8_t out[512]; ssize_t w; ssize_t r=sbc_encode(&s,pcm,sizeof pcm,out,sizeof out,&w);
 printf("read %zd wrote %zd codesize %zu framelen %zu dur %u\n",r,w,sbc_get_codesize(&s),sbc_get_frame_length(&s),sbc_get_frame_duration(&s)); printf("syncword %02x\n",out[0]); return 0; }
