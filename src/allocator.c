#include "allocator.h"
#include <stdbool.h>
#include <sys/mman.h>
#include <unistd.h>
#include <stdalign.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define DEFAULT_REGION_SIZE (64U * 1024U)
#define HEADER_MAGIC UINT64_C(0xA110CA7E5AFE1234)
#define FOOTER_MAGIC UINT64_C(0xF007E2B10C123456)

typedef struct{
   size_t total_size;
   uint64_t magic;
   size_t requested_size;
   bool is_free;
}block_header;

typedef struct{
   size_t total_size;
   uint64_t magic;
}block_footer;

struct region{
   struct region *next_region;
   size_t byte_count;
   block_header *first_block;
};

static struct region *regions = NULL;
static size_t active_region_count = 0;
static size_t active_mapped_bytes = 0;

size_t my_active_region_count(void){
   return active_region_count;
}

size_t my_active_mapped_bytes(void){
   return active_mapped_bytes;
}

static bool align_up(size_t byte_count, size_t alignment, size_t *rounded_result){
   if(alignment == 0 || rounded_result == NULL){
      return false;
   }
   size_t remainder = byte_count % alignment;
   size_t padding = (remainder == 0) ? 0 : alignment - remainder;
   if(byte_count > SIZE_MAX - padding){
      return false;
   }
   *rounded_result = byte_count + padding;
   return true;
}

static bool first_block_offset(size_t *offset){
   return align_up(sizeof(struct region), alignof(max_align_t), offset);
}

static bool block_header_span(size_t *span){
   return align_up(sizeof(block_header), alignof(max_align_t), span);
}

static bool block_footer_span(size_t *span){
   return align_up(sizeof(block_footer), alignof(max_align_t), span);
}

static bool get_page_size(size_t *page_size_out){
   long page_size = sysconf(_SC_PAGESIZE);

   if(page_size <= 0 || page_size_out == NULL){
      return false;
   }

   *page_size_out = (size_t)page_size;
   return true;
}

static bool required_region_size(size_t requested_payload, size_t *total_out){
   size_t first_offset;
   size_t header_span;
   size_t payload_span;
   size_t footer_span;

   if(total_out == NULL){
      return false;
   }

   if(!first_block_offset(&first_offset) ||
      !block_header_span(&header_span) ||
      !align_up(requested_payload, alignof(max_align_t), &payload_span) ||
      !block_footer_span(&footer_span)){
      return false;
   }

   size_t total = first_offset;
   if(total > SIZE_MAX - header_span){
      return false;
   }
   total += header_span;
   if(total > SIZE_MAX - payload_span){
      return false;
   }
   total += payload_span;
   if(total > SIZE_MAX - footer_span){
      return false;
   }
   total += footer_span;
   *total_out = total;
   return true;
}

static bool region_mapping_size(size_t requested_payload, size_t *mapping_size_out){
   size_t minimum_size;
   size_t page_size;
   size_t requested_mapping_size;

   if(mapping_size_out == NULL){
      return false;
   }

   if(!required_region_size(requested_payload, &minimum_size) || !get_page_size(&page_size)){
      return false;
   }

   requested_mapping_size = (minimum_size > DEFAULT_REGION_SIZE) ? minimum_size : DEFAULT_REGION_SIZE;
   return align_up(requested_mapping_size, page_size, mapping_size_out);
}

static struct region *map_region(size_t requested_payload){
   size_t mapping_size;

   if(!region_mapping_size(requested_payload, &mapping_size)){
      return NULL;
   }

   if(active_region_count == SIZE_MAX || active_mapped_bytes > SIZE_MAX - mapping_size){
      return NULL;
   }

   void *mapping = mmap(NULL, mapping_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

   if(mapping == MAP_FAILED){
      return NULL;
   }

   size_t first_offset;

   if(!first_block_offset(&first_offset)){
      munmap(mapping, mapping_size);
      return NULL;
   }

   struct region *new_region = mapping;
   new_region -> byte_count = mapping_size;
   new_region -> first_block = (block_header *)((unsigned char *)mapping + first_offset);

   size_t free_block_size = mapping_size - first_offset;

   new_region -> first_block -> total_size = free_block_size;
   new_region->first_block->magic = HEADER_MAGIC;
   new_region -> first_block -> requested_size = 0;
   new_region -> first_block -> is_free = true;

   size_t footer_span;

   if(!block_footer_span(&footer_span) || free_block_size < footer_span){
      munmap(mapping, mapping_size);
      return NULL;
   }

   block_footer *footer= (block_footer *)((unsigned char *)new_region -> first_block + free_block_size - footer_span);

   footer -> total_size = free_block_size;
   footer->magic = FOOTER_MAGIC;

   new_region -> next_region = regions;
   regions = new_region;
   active_region_count++;
   active_mapped_bytes += mapping_size;
   return new_region;
}

static void *allocate_from_block(block_header *block, size_t requested_size,
                                 size_t needed_block_size, size_t minimum_free_block_size,
                                 size_t header_span, size_t footer_span){
   if(block == NULL || !block -> is_free || block -> total_size < needed_block_size){
      return NULL;
   }           

   size_t original_block_size = block -> total_size;
   size_t remainder_size = original_block_size - needed_block_size;

   if(remainder_size >= minimum_free_block_size){
      block -> total_size = needed_block_size;
      block -> magic = HEADER_MAGIC;

      block_footer *allocated_footer = (block_footer *)((unsigned char *)block + needed_block_size - footer_span);
      allocated_footer -> total_size = needed_block_size;
      allocated_footer -> magic = FOOTER_MAGIC;

      block_header *remainder_block = (block_header *)((unsigned char *)block + needed_block_size);
      remainder_block -> total_size = remainder_size;
      remainder_block -> magic = HEADER_MAGIC;
      remainder_block -> requested_size = 0;
      remainder_block -> is_free = true;

      block_footer *remainder_footer = (block_footer *)((unsigned char *)block + original_block_size - footer_span);
      remainder_footer -> total_size = remainder_size;
      remainder_footer -> magic = FOOTER_MAGIC;
   }
   block -> magic = HEADER_MAGIC;

   block -> is_free = false;
   block -> requested_size = requested_size;

   return (unsigned char *)block + header_span;
}

void *my_malloc(size_t size){
   if(size == 0){
      return NULL;
   }

   size_t minimum_region_size;
   size_t first_offset;

   if(!required_region_size(size, &minimum_region_size) || !first_block_offset(&first_offset) || minimum_region_size < first_offset){
      return NULL;
   }
 
   size_t needed_block_size = minimum_region_size - first_offset;

   size_t header_span;
   if(!block_header_span(&header_span)){
      return NULL;
   }

   size_t footer_span;
   if(!block_footer_span(&footer_span)){
      return NULL;
   }

   size_t minimum_free_block_size = header_span;
   if(minimum_free_block_size > SIZE_MAX - alignof(max_align_t)){
      return NULL;
   }
   minimum_free_block_size += alignof(max_align_t);

   if(minimum_free_block_size > SIZE_MAX - footer_span){
      return NULL;
   }
   minimum_free_block_size += footer_span;

   for(struct region *current = regions; current != NULL; current = current -> next_region){
      size_t offset = first_offset;

      while(offset < current -> byte_count){
         block_header *block = (block_header *)((unsigned char *)current + offset);
         
         if(block -> total_size == 0 || block -> total_size > current -> byte_count - offset){
            return NULL;
         }

         if(block -> is_free && block -> total_size >= needed_block_size){
            return allocate_from_block(block, size, needed_block_size,
                                       minimum_free_block_size,
                                       header_span, footer_span);
         }

         offset += block -> total_size;
      }
   }

   struct region *new_region = map_region(size);
   if(new_region == NULL){
      return NULL;
   }

   block_header *block = new_region -> first_block;

   return allocate_from_block(block, size, needed_block_size,
                              minimum_free_block_size,
                              header_span, footer_span);
}

static void coalesce_next(struct region *current, block_header *block, size_t footer_span){
   unsigned char *region_start = (unsigned char *)current;
   size_t block_offset = (size_t)((unsigned char *)block - region_start);

   if(block_offset > current -> byte_count || block -> total_size > current -> byte_count - block_offset){
      abort();
   }

   size_t bytes_after_block = current -> byte_count - block_offset - block -> total_size;

   if(bytes_after_block == 0){
      return;
   }

   if(bytes_after_block < sizeof(block_header)){
      abort();
   }

   block_header *next_block = (block_header *)((unsigned char *)block + block -> total_size);

   if(next_block -> total_size == 0 || next_block -> total_size > bytes_after_block){
      abort();
   }

   if(!next_block -> is_free){
      return;
   }

   block -> total_size += next_block -> total_size;

   block_footer *footer = (block_footer *)((unsigned char *)block + block -> total_size -footer_span);
   footer -> total_size = block -> total_size;
   footer -> magic = FOOTER_MAGIC;
}

static void coalesce_previous(struct region *current, block_header *block, size_t first_offset, size_t footer_span){
   unsigned char *region_start = (unsigned char *)current;
   size_t block_offset = (size_t)((unsigned char *)block - region_start);

   if(block_offset == first_offset){
      return;
   }

   if(block_offset > current -> byte_count || footer_span > block_offset - first_offset){
      abort();
   }

   block_footer *previous_footer = (block_footer *)((unsigned char *)block - footer_span);
   size_t previous_size = previous_footer -> total_size;
   size_t bytes_before_block = block_offset - first_offset;

   if(previous_size == 0 || previous_size > bytes_before_block){
      abort();
   }

   size_t previous_offset = block_offset - previous_size;
   block_header *previous_block = (block_header *)(region_start + previous_offset);

   if(previous_block -> total_size != previous_size){
      abort();
   }

   if(!previous_block -> is_free){
      return;
   }

   if(previous_size > SIZE_MAX - block -> total_size){
      abort();
   }

   size_t merged_size = previous_size + block -> total_size;
   if(merged_size > current -> byte_count - previous_offset){
      abort();
   }

   previous_block -> total_size = merged_size;

   block_footer *footer = (block_footer *)(region_start + previous_offset + merged_size - footer_span);
   footer -> total_size = merged_size;
   footer -> magic = FOOTER_MAGIC;
}

static block_header *find_block(void *ptr, struct region **owner_out){
   uintptr_t candidate = (uintptr_t)ptr;
   size_t header_span;
   size_t first_offset;

   if(ptr == NULL || !block_header_span(&header_span) || !first_block_offset(&first_offset)){
      abort();
   }

   for(struct region *current = regions; current != NULL; current = current -> next_region){
      uintptr_t region_start = (uintptr_t)current;

      if(candidate < region_start){
         continue;
      }

      uintptr_t distance = candidate - region_start;
      if(distance >= (uintptr_t)current -> byte_count){
         continue;
      }

      size_t candidate_offset = (size_t)distance;
      size_t offset = first_offset;

      while(offset < current -> byte_count){
         if(sizeof(block_header) > current -> byte_count - offset){
            abort();
         }

         block_header *block = (block_header *)((unsigned char *)current + offset);
         if(block -> magic != HEADER_MAGIC){
            abort();
         }

         if(block -> total_size == 0 || block -> total_size > current -> byte_count - offset){
            abort();
         }

         if(candidate_offset == offset + header_span){
            if(owner_out != NULL){
               *owner_out = current;
            }
            return block;
         }

         offset += block->total_size;
      }
   }
   abort();
}


void my_free(void *ptr){
   if(ptr == NULL){
      return;
   }

   struct region *owner = NULL;
   block_header *block = find_block(ptr, &owner);

   if(!block -> is_free){
      size_t first_offset;
      size_t footer_span;

      if(!first_block_offset(&first_offset) || !block_footer_span(&footer_span)){
         abort();
      }

      block -> is_free = true;
      block -> requested_size = 0;

      coalesce_next(owner, block, footer_span);
      coalesce_previous(owner, block, first_offset, footer_span);
      return;
   }
   abort();
}

void *my_calloc(size_t nmemb, size_t size){
   if(nmemb != 0 && size > SIZE_MAX / nmemb){
      return NULL;
   }

   size_t total_size = nmemb * size;
   void *ptr = my_malloc(total_size);

   if(ptr != NULL){
      memset(ptr, 0, total_size);
   }

   return ptr;
}

void *my_realloc(void *ptr, size_t size){
   if(ptr == NULL){
      return my_malloc(size);
   }

   if(size == 0){
      my_free(ptr);
      return NULL;
   }

   block_header *old_block = find_block(ptr, NULL);
   if(old_block -> is_free){
      abort();
   }

   size_t old_size = old_block -> requested_size;
   if(size == old_size){
      return ptr;
   }

   void *new_ptr = my_malloc(size);
   if(new_ptr == NULL){
      return NULL;
   }

   size_t copy_size = (old_size < size) ? old_size : size;
   memcpy(new_ptr, ptr, copy_size);
   my_free(ptr);

   return new_ptr;
}

void my_destroy(void){
   while(regions != NULL){
      struct region *current = regions;
      struct region *next_region = current -> next_region;
      size_t byte_count = current -> byte_count;

      if(active_region_count == 0 || active_mapped_bytes < byte_count){
         abort();
      }

      regions = next_region;

      if(munmap(current, byte_count) != 0){
         abort();
      }

      active_region_count--;
      active_mapped_bytes -= byte_count;
   }
}

int my_heap_check(void){
   size_t first_offset;
   size_t header_span;
   size_t footer_span;

   if(!first_block_offset(&first_offset) || !block_header_span(&header_span) || !block_footer_span(&footer_span)){
      return 0;
   }

   size_t region_count = 0;
   size_t mapped_bytes = 0;

   for(struct region *current = regions; current != NULL; current = current -> next_region){
      if(region_count == SIZE_MAX || mapped_bytes > SIZE_MAX - current->byte_count){
         return 0;
      }

      region_count++;
      mapped_bytes += current->byte_count;

      if(current -> byte_count < first_offset){
         return 0;
      }

      if(current -> first_block != (block_header *)((unsigned char *)current + first_offset)){
         return 0;
      }

      size_t offset = first_offset;
      bool previous_block_free = false;

      while(offset < current -> byte_count){
         size_t remaining = current -> byte_count - offset;

         if(sizeof(block_header) > remaining){
            return 0;
         }

         block_header *block = (block_header *)((unsigned char *)current + offset);
         if (block -> magic != HEADER_MAGIC){
            return 0;
         }

         if(block -> total_size == 0 || block -> total_size > remaining){
            return 0;
         }

         if(block -> total_size < header_span || block -> total_size - header_span < footer_span){
            return 0;
         }

         block_footer *footer = (block_footer *)((unsigned char *)block + block -> total_size - footer_span);

         if(footer -> magic != FOOTER_MAGIC || footer -> total_size != block -> total_size){
            return 0;
         }

         if(previous_block_free && block -> is_free){
            return 0;
         }

         size_t alignment = alignof(max_align_t);

         if(block -> total_size % alignment != 0 || (uintptr_t)((unsigned char *)block + header_span) % alignment != 0){
            return 0;
         }

         size_t payload_capacity = block -> total_size - header_span - footer_span;

         if(block -> is_free){
            if(block -> requested_size != 0){
               return 0;
            }
         }
         else if(block -> requested_size == 0 || block -> requested_size > payload_capacity){
            return 0;
         }
         
         
         previous_block_free = block -> is_free;
         offset += block -> total_size;
      }
   }
   
   if(region_count != active_region_count || mapped_bytes != active_mapped_bytes){
      return 0;
   }
   return 1;
}
