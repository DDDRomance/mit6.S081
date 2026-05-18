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

struct {
  struct spinlock lock;
  struct buf buf[NBUF];

  // Linked list of all buffers, through prev/next.
  // Sorted by how recently the buffer was used.
  // head.next is most recent, head.prev is least.
  // struct buf head;
} bcache;

struct hashpoint{
  struct hashpoint *next;
  int position;
} ;

struct spinlock bcache_locks[PRIME];
struct hashpoint *bucket[PRIME];

void 
push_hashtable (uint dev, uint lockno, int position){
  int hash_value = lockno % PRIME;
  struct hashpoint *it = (struct hashpoint *)kalloc();
  if (it == 0) panic("kalloc!");
  it->position = position;
  acquire (&bcache_locks[hash_value]);
  it->next = bucket[hash_value];
  bucket[hash_value] = it;
  release (&bcache_locks[hash_value]);
}

void
dele_hashtable (uint dev, uint lockno){
  int hash_value = lockno % PRIME;
  acquire (&bcache_locks[hash_value]);
  struct hashpoint *it = bucket[hash_value];
  // 空桶，无需删除
  if(it == 0){
    release(&bcache_locks[hash_value]);
    return;
  }
  struct hashpoint *victim = 0;
  // 检查第一个节点
  struct buf *b = &bcache.buf[it->position];
  if(b->dev == dev && b->blockno == lockno){
    victim = it;
    bucket[hash_value] = it->next;
  } else {
    // 遍历后续节点
    for (;it->next != 0;it = it->next){
      b = &bcache.buf[it->next->position];
      if (b->dev == dev && b->blockno == lockno){
        victim = it->next;
        it->next = it->next->next;
        break;
      }
    }
  }
  release(&bcache_locks[hash_value]);
  // 锁释放后再 kfree，避免 kmem锁 vs bcache_locks 死锁
  if(victim)
    kfree((void*)victim);
}

void
binit(void)
{
  struct buf *b;

  initlock(&bcache.lock, "bcache");

  // Initialize buffers
  for(b = bcache.buf; b < bcache.buf+NBUF; b++) {
    initsleeplock(&b->lock, "buffer");
    b->lastuse = 0;    // 初始化为最旧的，让它们优先被回收
  }
  for(int i = 0;i < PRIME;++ i) initlock (&bcache_locks[i], "bcache");
}

// Look through buffer cache for block on device dev.
// If not found, allocate a buffer.
// In either case, return locked buffer.
static struct buf*
bget(uint dev, uint blockno)
{
  struct buf *b;
  struct hashpoint *it;
  // acquire(&bcache.lock);

  // Is the block already cached?
  int hash_value = blockno % PRIME;
  acquire (&bcache_locks[hash_value]);
  for(it = bucket[hash_value];it != 0;it = it->next){
    b = bcache.buf + it->position;
    if(b->dev == dev && b->blockno == blockno){
      // b->refcnt++;
      __sync_fetch_and_add(&b->refcnt, 1);
      b->lastuse = ticks;
      // release(&bcache.lock);
      release(&bcache_locks[hash_value]);
      acquiresleep(&b->lock);
      return b;
    }
  }
  release (&bcache_locks[hash_value]);
  int min_time = ticks;
  struct buf *victim = 0;
  // Not cached.
  // Recycle the least recently used (LRU) unused buffer.
  acquire (&bcache.lock);
  for(b = bcache.buf; b < bcache.buf + NBUF; ++ b){
    if(b->refcnt == 0 && min_time >= b->lastuse) {
      min_time = b->lastuse;
      victim = b;
    }
  }
  if (victim == 0)
    panic("bget: no buffers");
  // 从哈希表中删除旧条目
  dele_hashtable(victim->dev, victim->blockno);
  victim->dev = dev;
  victim->blockno = blockno;
  victim->lastuse = ticks;
  victim->valid = 0;
  victim->refcnt = 1;
  push_hashtable (dev, blockno, victim - bcache.buf);
  release (&bcache.lock);
  // release(&bcache.lock);
  acquiresleep(&victim->lock);
  return victim;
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
void brelse(struct buf *b) {
  if(!holdingsleep(&b->lock))
    panic("brelse");
  releasesleep(&b->lock);
  __sync_fetch_and_add(&b->refcnt, -1);
  b->lastuse = ticks;
}

void bpin(struct buf *b) {
  __sync_fetch_and_add(&b->refcnt, 1);
}

void bunpin(struct buf *b) {
  __sync_fetch_and_add(&b->refcnt, -1);
}