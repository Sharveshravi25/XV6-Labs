// Physical memory allocator, for user processes,
// kernel stacks, page-table pages,
// and pipe buffers. Allocates whole 4096-byte pages.

#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "riscv.h"
#include "defs.h"

#define NSTEAL 32

void freerange(void *pa_start, void *pa_end);

extern char end[]; // first address after kernel.
                   // defined by kernel.ld.

struct run {
  struct run *next;
};

struct {
  struct spinlock lock;
  struct run *freelist;
  char lock_name[10];
} kmem[NCPU];  

void
kinit()
{
  for (int i = 0; i < NCPU; i++) {
    snprintf(kmem[i].lock_name, sizeof(kmem[i].lock_name), "kmem%d", i);
    initlock(&kmem[i].lock, kmem[i].lock_name);
  }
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

// Free the page of physical memory pointed at by v,
// which normally should have been returned by a
// call to kalloc().  (The exception is when
// initializing the allocator; see kinit above.)
void
kfree(void *pa)
{
  struct run *r;

  if(((uint64)pa % PGSIZE) != 0 || (char*)pa < end || (uint64)pa >= PHYSTOP)
    panic("kfree");

  // Fill with junk to catch dangling refs.
  memset(pa, 1, PGSIZE);

  r = (struct run*)pa;

  push_off();
  int id = cpuid();

  acquire(&(kmem[id]).lock);
  r->next = (kmem[id]).freelist;
  (kmem[id]).freelist = r;
  release(&(kmem[id]).lock);
  pop_off();
}

// Allocate one 4096-byte page of physical memory.
// Returns a pointer that the kernel can use.
// Returns 0 if the memory cannot be allocated.

//Version: To steal NSTEAL pages in total from remaining cores
void *
kalloc(void)
{
  struct run *r;

  push_off();
  int id = cpuid();

  acquire(&(kmem[id]).lock);
  r = (kmem[id]).freelist;
  if(r)
    (kmem[id]).freelist = r->next;
  release(&(kmem[id]).lock);

  if(!r){
    int count = 0;
    struct run* head;
    struct run* tail;
    struct run* prev;
    int flag = 0;

    for(int i = 0; i < NCPU; i++){
      if(i != id){
        acquire(&(kmem[i]).lock);
        head = (kmem[i]).freelist;
        
        if(head){   
          tail = head->next; 
          prev = head;    
          count++;     
          while(tail){
            count++;
            prev = tail;
            tail = tail->next;
            if(count == NSTEAL) break;                    
          }        
          if(count == NSTEAL)(kmem[i]).freelist = tail;   
          else (kmem[i]).freelist = tail;
        } 
        release(&(kmem[i]).lock);
        
        if(head){
            acquire(&(kmem[id]).lock);
            prev->next = (kmem[id]).freelist;   
            if(flag == 0){
               flag = 1;
               r = head;
               (kmem[id]).freelist = head->next;
            }
            else (kmem[id]).freelist = head;
            release(&(kmem[id]).lock);
        }
      }
      if(count == NSTEAL) break;          
    }
  }
  
  pop_off();

  if(r)
    memset((char*)r, 5, PGSIZE); // fill with junk
  return (void*)r;
 
}

//Normal 1 page stealing from freelist
void *
kalloc2(void)
{
  struct run *r;

  push_off();
  int id = cpuid();

  acquire(&(kmem[id]).lock);
  r = (kmem[id]).freelist;
  if(r)
    (kmem[id]).freelist = r->next;
  release(&(kmem[id]).lock);

  if(!r){
    for(int i = 0; i < NCPU; i++){
      if(i != id){
        acquire(&(kmem[i]).lock);
        r = (kmem[i]).freelist;
        if(r)
          (kmem[i]).freelist = r->next;
        release(&(kmem[i]).lock);
        if(r) break;
      }
    }
  }
   pop_off();

  if(r)
    memset((char*)r, 5, PGSIZE); // fill with junk
  return (void*)r;
 
}



