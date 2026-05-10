// Physical memory allocator, for user processes,
// kernel stacks, page-table pages,
// and pipe buffers. Allocates whole 4096-byte pages.

#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "riscv.h"
#include "defs.h"

void freerange(void *pa_start, void *pa_end);

extern char end[]; // first address after kernel.
                   // defined by kernel.ld.

int refcount[PHYSTOP / PGSIZE];

struct run {
  struct run *next;
};

struct {
  struct spinlock lock;
  struct run *freelist;
} kmem;

void
kinit()
{
  initlock(&kmem.lock, "kmem");
  freerange(end, (void*)PHYSTOP);
}

void
freerange(void *pa_start, void *pa_end)
{
  char *p;
  p = (char*)PGROUNDUP((uint64)pa_start);
  for(; p + PGSIZE <= (char*)pa_end; p += PGSIZE)
    kfree(p);
}

// Free the page of physical memory pointed at by pa,
// which normally should have been returned by a
// call to kalloc().  (The exception is when
// initializing the allocator; see kinit above.)
void
kfree(void *pa)
{

  if(((uint64)pa % PGSIZE) != 0 || (char*)pa < end || (uint64)pa >= PHYSTOP)
    panic("kfree");
  acquire(&kmem.lock);
  int refpos = PA2REF(pa);
  if (refcount[refpos] > 0){
    refcount[refpos] --;
    if (refcount[refpos] > 0) return release (&kmem.lock);
  }
  struct run *r;

  // Fill with junk to catch dangling refs.
  memset(pa, 1, PGSIZE);

  r = (struct run*)pa;

  r->next = kmem.freelist;
  kmem.freelist = r;
  release(&kmem.lock);
}

// Allocate one 4096-byte page of physical memory.
// Returns a pointer that the kernel can use.
// Returns 0 if the memory cannot be allocated.
void *
kalloc(void)
{
  struct run *r;

  acquire(&kmem.lock);
  r = kmem.freelist;
  if(r)
    kmem.freelist = r->next;
  release(&kmem.lock);

  if(r){
    refcount[PA2REF(r)] = 1;
    memset((char*)r, 5, PGSIZE); // fill with junk
  }
  return (void*)r;
}

void
copy_on_write (pagetable_t pagetable, uint64 fault_va){
  pte_t *pte = walk(pagetable, fault_va, 0);
  uint64 pa = PTE2PA (*pte);
  uint64 flags = PTE_FLAGS (*pte);
  flags &= ~PTE_COW;
  char *mem;
  if ((mem = kalloc()) == 0) panic("error: cannot kalloc");
  memmove (mem, (char *)pa, PGSIZE);
  *pte = PA2PTE(mem) | PTE_V | PTE_W | flags;
  // refcount[PA2REF(pa)] --;
  kfree ((void *)pa);
  // mappages (pagetable, PGROUNDDOWN(fault_va), PGSIZE, (uint64)mem, flags);
}

void
changerefc (uint64 ref, int val){
  acquire (&kmem.lock);
  refcount[ref] += val;
  release (&kmem.lock);
}