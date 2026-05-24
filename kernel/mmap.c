#include "types.h"
# include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "sleeplock.h"
#include "fs.h"
#include "fcntl.h"
#include "file.h"

uint64
find_empty_addr (int len){
    struct proc *p = myproc ();
    uint64 start = 0x40000000;
    while (1){
        int conflict = 0;
        for (int i = 0;i < p->vmacnt;++ i)
            if (!(p->ovma[i].addr >= start + len || start >= p->ovma[i].addr + p->ovma[i].length)){
                conflict = 1;
                start = PGROUNDUP(p->ovma[i].addr + p->ovma[i].length);
                break;
            }
        if (!conflict) break;
    }
    return start;
}

int
handle_mmap_fault(uint64 va){
    int i, scause = r_scause();
    struct proc *p = myproc();
    for (i = 0;i < p->vmacnt;++ i)
        if (p->ovma[i].addr <= va && va <= p->ovma[i].addr + p->ovma[i].length - 1) break;
    if (i == p->vmacnt) return 0;
    if (scause == 13 && !(p->ovma[i].prot & PROT_READ)) return 0;
    if (scause == 15 && !(p->ovma[i].prot & PROT_WRITE)) return 0;
    pte_t *pte = walk(p->pagetable, va, 1);
    if (pte == 0) return 0;
        uint64 pa = (uint64)kalloc();
    if (pa == 0) return 0;
    memset((void*)pa, 0, PGSIZE);
    uint64 va0 = (va >> 12) << 12;
    uint64 pa0 = pa;
        ilock(p->ovma[i].ofile->ip);
    int rcnt = readi(p->ovma[i].ofile->ip, 0, pa0, p->ovma[i].offset + (va0 - p->ovma[i].addr), PGSIZE);
    iunlock(p->ovma[i].ofile->ip);
    if (rcnt < 0)
      return 0;
    int pte_flags = PTE_U | PTE_V;
    if (p->ovma[i].prot & PROT_READ) pte_flags |= PTE_R;
    if (p->ovma[i].prot & PROT_WRITE) pte_flags |= PTE_W;
    if (p->ovma[i].prot & PROT_EXEC) pte_flags |= PTE_X;
    *pte = PA2PTE(pa) | pte_flags;
    return 1;
}

void
vma_cleanup(struct proc *p)
{
  for (int i = 0; i < p->vmacnt; i++) {
    uint64 va = p->ovma[i].addr;
    uint64 end = va + p->ovma[i].length;
    for (; va < end; va += PGSIZE) {
      pte_t *pte = walk(p->pagetable, va, 0);
      if (pte == 0 || (*pte & PTE_V) == 0)
        continue;
      uint64 pa = PTE2PA(*pte);
      if (pa != 0)
        kfree((void*)pa);
      *pte = 0;
    }
    if (p->ovma[i].ofile)
      fileclose(p->ovma[i].ofile);
  }
  p->vmacnt = 0;
}

struct vma*
find_vma(uint64 va){
    struct proc *p = myproc();
    for (int i = 0;i < p->vmacnt;++ i)
        if (p->ovma[i].addr <= va && va <= p->ovma[i].addr + p->ovma[i].length - 1)
            return &p->ovma[i];
    return 0;
}