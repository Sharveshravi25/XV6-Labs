// Buffer cache.
//
// The buffer cache is a linked list of buf structures holding
// cached copies of disk block contents.  Caching disk blocks
// in memory reduces the number of disk reads and also provides
// a synchronization point for disk blocks used by multiple processes.
//
// Interface:
// * To get a buffer for a particular disk block, call bread.
// * After changing buffer data, call bwrite to write it to disk.
// * When done with the buffer, call brelse.
// * Do not use the buffer after calling brelse.
// * Only one process at a time can use a buffer,
//     so do not keep them longer than necessary.


#include "types.h"
#include "param.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "riscv.h"
#include "defs.h"
#include "fs.h"
#include "buf.h"
#include "stdint.h"

#define PRIME 13

struct {
  struct spinlock lock;
  struct buf buf[NBUF];

  // Linked list of all buffers, through prev/next.
  // Sorted by how recently the buffer was used.
  // head.next is most recent, head.prev is least.
  struct buf buckets[PRIME];
  struct spinlock bucket_locks[PRIME];
  char lock_name[PRIME][10];
} bcache;

void
binit(void)
{
  struct buf *b;

  initlock(&bcache.lock, "bcache");
  for (int i = 0; i < PRIME; i++) {
    snprintf(bcache.lock_name[i], sizeof(bcache.lock_name[i]), "bcache%d", i);
    initlock(&bcache.bucket_locks[i], bcache.lock_name[i]);
    bcache.buckets[i].prev = &bcache.buckets[i];
    bcache.buckets[i].next = &bcache.buckets[i];
  }
  // Create linked list of buffers  
  for(b = bcache.buf; b < bcache.buf+NBUF; b++){
    int i = ((int) (b - bcache.buf)) % PRIME;
    b->next = bcache.buckets[i].next;
    b->prev = &bcache.buckets[i];
    initsleeplock(&b->lock, "buffer");
    bcache.buckets[i].next->prev = b;
    bcache.buckets[i].next = b;
  }
}

// Look through buffer cache for block on device dev.
// If not found, allocate a buffer.
// In either case, return locked buffer.
static struct buf*
bget(uint dev, uint blockno)
{
  struct buf *b;

  acquire(&bcache.bucket_locks[blockno%PRIME]);

  // Is the block already cached?
  for(b = bcache.buckets[blockno%PRIME].next; b != &bcache.buckets[blockno%PRIME]; b = b->next){
    if(b->dev == dev && b->blockno == blockno){
      b->refcnt++;
      release(&bcache.bucket_locks[blockno%PRIME]);
      acquiresleep(&b->lock);
      return b;
    }
  }
  release(&bcache.bucket_locks[blockno%PRIME]);

 
  // Not cached.
  // Recycle the least recently used (LRU) unused buffer.
  acquire(&bcache.lock);
  acquire(&bcache.bucket_locks[blockno%PRIME]);
  for(b = bcache.buckets[blockno%PRIME].next; b != &bcache.buckets[blockno%PRIME]; b = b->next){
    if(b->dev == dev && b->blockno == blockno){
      b->refcnt++;
      release(&bcache.bucket_locks[blockno%PRIME]);
      release(&bcache.lock);
      acquiresleep(&b->lock);
      return b;
    }
  }

  struct buf * LRU = 0;
  uint min_tick = UINT32_MAX;
  int LRU_id;

  for(int i = 0; i < PRIME; i++){
    if(i != blockno%PRIME) acquire(&bcache.bucket_locks[i]);

    for(b = bcache.buckets[i].next;b != &bcache.buckets[i]; b=b->next){
      if(b->refcnt == 0 && (LRU == 0 || b->timestamp < min_tick)){
         LRU = b;
         min_tick = b->timestamp;
         LRU_id = i;
      }
    }

    if(i != blockno%PRIME) release(&bcache.bucket_locks[i]);
  }

  if(LRU == 0)  panic("bget: no buufers");  

  if(LRU_id != blockno%PRIME){      
    acquire(&bcache.bucket_locks[LRU_id]);
    if(LRU->refcnt != 0){
      release(&bcache.bucket_locks[LRU_id]);
      release(&bcache.bucket_locks[blockno%PRIME]);
      release(&bcache.lock);
      return bget(dev,blockno);
    }
    LRU->next->prev = LRU->prev;
    LRU->prev->next = LRU->next;
    release(&bcache.bucket_locks[LRU_id]);
    
    LRU->next = bcache.buckets[blockno%PRIME].next;
    LRU->prev = &bcache.buckets[blockno%PRIME];
    bcache.buckets[blockno%PRIME].next->prev = LRU;
    bcache.buckets[blockno%PRIME].next = LRU;
  }
  LRU->dev = dev;
  LRU->blockno = blockno;
  LRU->refcnt = 1;
  LRU->valid = 0;

  release(&bcache.bucket_locks[blockno%PRIME]);
  release(&bcache.lock);
  acquiresleep(&LRU->lock);
  return LRU;
  
}

// Return a locked buf with the contents of the indicated block.
struct buf*
bread(uint dev, uint blockno)
{
  struct buf *b;

  b = bget(dev, blockno);
  if(!b->valid) {
    virtio_disk_rw(b, 0);
    b->valid = 1;
  }
  return b;
}

// Write b's contents to disk.  Must be locked.
void
bwrite(struct buf *b)
{
  if(!holdingsleep(&b->lock))
    panic("bwrite");
  virtio_disk_rw(b, 1);
}

// Release a locked buffer.
// Move to the head of the most-recently-used list.
void
brelse(struct buf *b)
{
  if(!holdingsleep(&b->lock))
    panic("brelse");

  releasesleep(&b->lock);

  acquire(&bcache.bucket_locks[(b->blockno)%PRIME]);
  b->refcnt--;
  if (b->refcnt == 0) {
    // no one is waiting for it.
    b->timestamp = ticks;
  }
  
  release(&bcache.bucket_locks[(b->blockno)%PRIME]);
}

void
bpin(struct buf *b) {
  acquire(&bcache.bucket_locks[(b->blockno)%PRIME]);
  b->refcnt++;
  release(&bcache.bucket_locks[(b->blockno)%PRIME]);
}

void
bunpin(struct buf *b) {
  acquire(&bcache.bucket_locks[(b->blockno)%PRIME]);
  b->refcnt--;
  release(&bcache.bucket_locks[(b->blockno)%PRIME]);
}


