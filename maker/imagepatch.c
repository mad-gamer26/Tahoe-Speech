// imagepatch PATCH OUT: turns the "cryptex" part of an Apple installer into a disk image, with macOS's own library
#include <stdio.h>
#include <stdint.h>
typedef struct { void *a,*b; const char *in,*out,*patch; uint32_t f1,threads,verbose; char room[64]; } Patch;
int64_t RawImagePatch(Patch*);
int main(int c,char **v){ if(c!=3) return 2; Patch p={.out=v[2],.patch=v[1]}; return RawImagePatch(&p)!=0; }
