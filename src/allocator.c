#include "allocator.h"
#include <stdbool.h>
#include <sys/mman.h>
#include <unistd.h>
#include <stdalign.h>
#include <stdint.h>

#define DEFAULT_REGION_SIZE (64U * 1024U)

typedef struct{
   size_t total_size;
   size_t requested_size;
   bool is_free;
}block_header;

typedef struct{
   size_t total_size;
}block_footer;

struct region{
   struct region *next_region;
   size_t byte_count;
   block_header *first_block;
};

static struct region *regions = NULL;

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
   new_region -> first_block -> requested_size = 0;
   new_region -> first_block -> is_free = true;

   size_t footer_span;

   if(!block_footer_span(&footer_span) || free_block_size < footer_span){
      munmap(mapping, mapping_size);
      return NULL;
   }

   block_footer *footer= (block_footer *)((unsigned char *)new_region -> first_block + free_block_size - footer_span);

   footer -> total_size = free_block_size;

   new_region -> next_region = regions;
   regions = new_region;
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

   block_footer *allocated_footer = (block_footer *)((unsigned char *)block + needed_block_size - footer_span);
   allocated_footer -> total_size = needed_block_size;

   block_header *remainder_block = (block_header *)((unsigned char *)block + needed_block_size);
   remainder_block -> total_size = remainder_size;
   remainder_block -> requested_size = 0;
   remainder_block -> is_free = true;

   block_footer *remainder_footer = (block_footer *)((unsigned char *)block + original_block_size - footer_span);
   remainder_footer -> total_size = remainder_size;
   }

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


/* region: [region metadata][block][block]...
   block:  [header][payload][footer] 
           <----total block size---> 
           mapping start
               ↓
      [ region metadata ][ alignment padding ][ first block ][ next block ... ]*/