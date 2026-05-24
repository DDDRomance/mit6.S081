#include "types.h"
#include "riscv.h"
#include "defs.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "proc.h"
#include "fcntl.h"
#include "fs.h"
#include "sleeplock.h"
#include "file.h"

uint64
sys_exit(void)
{
  int n;
  argint(0, &n);
  exit(n);
  return 0;  // not reached
}

uint64
sys_getpid(void)
{
  return myproc()->pid;
}

uint64
sys_fork(void)
{
  return fork();
}

uint64
sys_wait(void)
{
  uint64 p;
  argaddr(0, &p);
  return wait(p);
}

uint64
sys_sbrk(void)
{
  uint64 addr;
  int n;

  argint(0, &n);
  addr = myproc()->sz;
  if(growproc(n) < 0)
    return -1;
  return addr;
}

uint64
sys_sleep(void)
{
  int n;
  uint ticks0;

  argint(0, &n);
  if(n < 0)
    n = 0;
  acquire(&tickslock);
  ticks0 = ticks;
  while(ticks - ticks0 < n){
    if(killed(myproc())){
      release(&tickslock);
      return -1;
    }
    sleep(&ticks, &tickslock);
  }
  release(&tickslock);
  return 0;
}

uint64
sys_kill(void)
{
  int pid;

  argint(0, &pid);
  return kill(pid);
}

// return how many clock tick interrupts have occurred
// since start.
uint64
sys_uptime(void)
{
  uint xticks;

  acquire(&tickslock);
  xticks = ticks;
  release(&tickslock);
  return xticks;
}


uint64
sys_mmap(void){
  int length, prot, flags, fd;
  argint (1, &length),argint (2, &prot),argint (3, &flags),argint (4, &fd);
  struct proc *p = myproc();
  if ((flags & MAP_SHARED) && (prot & PROT_WRITE) && !p->ofile[fd]->writable) return -1;
  int nvma = p->vmacnt ++;
  p->ovma[nvma].addr = find_empty_addr(length);
  p->ovma[nvma].length = length;
  p->ovma[nvma].flags = flags;
  p->ovma[nvma].ofile = p->ofile[fd];
  p->ovma[nvma].prot = prot;
  p->ovma[nvma].offset = 0;
  filedup (p->ofile[fd]);
  // p->ofile[fd]->ip->addrs[0];
  return p->ovma[nvma].addr;
}

uint64
sys_munmap(void){
  uint64 addr;
  int len;
  argaddr (0, &addr);
  argint (1,&len);
  struct proc *p = myproc ();
  uint64 start = PGROUNDDOWN (addr);
  uint64 end = PGROUNDUP(addr + len);
  for (uint64 va = start;va < end;va += PGSIZE){
    struct vma *ivma = find_vma(va);
    if (ivma == 0) continue;
    if(ivma->flags & MAP_SHARED){
      pte_t *pte = walk(p->pagetable, va, 0);
      if (pte == 0 || (*pte & PTE_V) == 0) continue;
      if ((*pte & PTE_D) == 0) continue;
      begin_op();
      ilock (ivma->ofile->ip);
      writei(ivma->ofile->ip, 1, va, ivma->offset + (va - ivma->addr), PGSIZE);
      iunlock (ivma->ofile->ip);
      end_op();
    }
  }
  // uvmunmap (p->pagetable, start, (end - start) / PGSIZE, 1);
  for (uint64 va = start;va < end;va += PGSIZE){
    pte_t *pte = walk (p->pagetable, va, 0);
    if (pte == 0 || (*pte & PTE_V) == 0) continue;
    uint64 pa = PTE2PA(*pte);
    if (pa) kfree ((void*)pa);
    *pte = 0;
  }
  int new_vmacnt = 0;
  for (int i = 0;i < p->vmacnt;++ i){
    struct vma ivma = p->ovma[i];
    if (start <= ivma.addr && ivma.addr + ivma.length <= end){
      fileclose(ivma.ofile);
      continue;
    }
    if (start == ivma.addr){
      ivma.addr = end;
      ivma.length -= end - start;
      ivma.offset += end - start;
      p->ovma[new_vmacnt ++] = ivma;
    }
    else if (end == ivma.addr + ivma.length){
      ivma.length -= end - start;
      p->ovma[new_vmacnt ++] = ivma;
    }
    else
      p->ovma[new_vmacnt ++] = ivma;
  }
  p->vmacnt = new_vmacnt;
  return 0;
}