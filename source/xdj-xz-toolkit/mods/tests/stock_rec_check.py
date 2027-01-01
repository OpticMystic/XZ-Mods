"""check.py DIR: the harness's sawtooth through the recorded files: frames, header, and whether a file follows the one before without a gap."""
import struct,sys,glob,os
import array
def frames(path):
    d=open(path,'rb').read()
    riff=struct.unpack_from('<I',d,4)[0]; i=d.find(b'data',12,200); size=struct.unpack_from('<I',d,i+4)[0]
    body=d[i+8:i+8+size]
    a=array.array('h'); a.frombytes(body[:len(body)//4*4])
    return riff,i+8,size,len(d),a[0::2]
prev=None; total=0
for p in sorted(glob.glob(sys.argv[1]+'/*')):
    try: riff,off,size,length,left=frames(p)
    except Exception as e: print(os.path.basename(p),'unreadable:',e, os.path.getsize(p)); continue
    # the sawtooth rises by 0.2/20011 of full scale per frame: step in 16 bit about 0.327; find resets (period 20011) and jumps
    jumps=[k for k in range(1,len(left)) if not (0<=left[k]-left[k-1]<=2 or left[k]-left[k-1]<-6000)]
    seam=''
    if prev is not None and len(left):
        d=left[0]-prev; seam=' seam step %d (%s)'%(d,'continuous' if 0<=d<=2 or d<-6000 else 'GAP')
    print('%s: file %d bytes, header says riff %d data %d at %d (%s), %d frames %.2f s, %d jumps inside%s'%(os.path.basename(p),length,riff,size,off,
          'matches' if riff==length-8 and size==length-off else 'DIFFERS',len(left),len(left)/44100,len(jumps),seam))
    if len(left): prev=left[-1]
    total+=len(left)
print('total',total,'frames')
