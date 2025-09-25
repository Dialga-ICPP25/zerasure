/**
 * @file pm.h
 * @brief Persistent Memory Management Header
 * 
 * This header file provides the interface and data structures for managing
 * persistent memory (PMEM) operations. It includes functions for:
 * - Initializing persistent memory
 * - Managing memory allocation
 * - Handling PMEM device operations
 * 
 * The file uses libpmem2 library for low-level PMEM operations and provides
 * a higher-level abstraction for memory management. It defines the basic
 * data type (pm_addr) for persistent memory addresses and maintains global
 * state for memory allocation tracking.
 * 
 * Key features:
 * - Device initialization and mapping
 * - Memory allocation tracking
 * - Error handling and reporting
 * - Integration with libpmem2
 */

#ifndef PM_H
#define PM_H

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <libpmem2.h>
#include <immintrin.h> // For _mm_clflushopt

typedef unsigned char pm_addr;

// Global variable to track current allocation position
static pm_addr *current_addr = NULL;

#define NEED_FLUSH 0
#define NEED_FENCE 0
#define EARLY_FLUSH 0

void *malloc_aligned(size_t size) {
    long pagesize = sysconf(_SC_PAGESIZE);  // default pagesize is 4096
    if (pagesize < 0) {
        perror("sysconf");
        return NULL;
    }

    /* allocate a page size aligned local memory pool */
    void *mem;
    int ret = posix_memalign(&mem, (size_t)pagesize, size);
    if (ret) {
        printf("posix_memalign failed\n");
        return NULL;
    }

    /* zero the allocated memory */
    memset(mem, 0, size);

    return mem;
}

/**
 * @brief Initialize persistent memory and return the starting address and size.
 * @param dev_path Path to the persistent memory device.
 * @param size Output parameter to store the size of the persistent memory.
 * @return pm_addr* Starting address of the persistent memory, or NULL on failure.
 */
pm_addr* init_pmem(const char* dev_path) {
    if (!dev_path) {
        fprintf(stderr, "Invalid arguments\n");
        return NULL;
    }

    // Open the device file
    int fd = open(dev_path, O_RDWR);
    if (fd < 0) {
        perror("open");
        return NULL;
    }

    // Initialize libpmem2
    struct pmem2_config* cfg = NULL;
    struct pmem2_map* map = NULL;
    struct pmem2_source* src = NULL;

    // Create a new configuration
    if (pmem2_config_new(&cfg)) {
        pmem2_perror("pmem2_config_new");
        close(fd);
        return NULL;
    }

    // Create a source from the file descriptor
    if (pmem2_source_from_fd(&src, fd)) {
        pmem2_perror("pmem2_source_from_fd");
        pmem2_config_delete(&cfg);
        close(fd);
        return NULL;
    }

    // Set the required store granularity (page level)
    if (pmem2_config_set_required_store_granularity(cfg, PMEM2_GRANULARITY_PAGE)) {
        pmem2_perror("pmem2_config_set_required_store_granularity");
        pmem2_source_delete(&src);
        pmem2_config_delete(&cfg);
        close(fd);
        return NULL;
    }

    // Map the memory
    if (pmem2_map_new(&map, cfg, src)) {
        pmem2_perror("pmem2_map_new");
        pmem2_source_delete(&src);
        pmem2_config_delete(&cfg);
        close(fd);
        return NULL;
    }

    // Get the mapped address and size
    pm_addr* global_start = (pm_addr*)pmem2_map_get_address(map);
    current_addr = global_start;
    size_t size = pmem2_map_get_size(map);
    printf("PM Mapped size: %.2f GB\n", (double) size / (1024 * 1024 * 1024));

    // Clean up configuration and source (the map must remain)
    pmem2_config_delete(&cfg);
    pmem2_source_delete(&src);
    
    // Return the starting address
    return global_start;
}

/**
 * Allocate aligned memory from persistent memory pool
 * @param size Requested memory size
 * @return Pointer to allocated memory or NULL if out of space
 * 
 * Simple 256-byte aligned allocator using pointer bumping.
 * Single-threaded only.
 */
pm_addr* pm_alloc(size_t size) {
    // Round up to 256-byte boundary
    size_t aligned_size = (size + 255) & ~255;
    
    // Bump pointer allocation
    pm_addr* allocated_addr = current_addr;
    current_addr = (pm_addr*)((uintptr_t)current_addr + aligned_size);
    
    return allocated_addr;
}

/**
 * a posix_memalign like wrapper for pm_alloc
 * @param memptr Pointer to store allocated memory address
 * @param alignment Ignored parameter (kept for compatibility)
 * @param size Requested memory size
 * 
 * This is a wrapper function that uses pm_alloc internally.
 * The alignment parameter is ignored since pm_alloc always
 * returns 256-byte aligned memory.
 */
int pm_alloc_align(char **memptr, size_t alignment, size_t size)
{
    // Simply call pm_alloc and store the result
    *memptr = (char*) pm_alloc(size);
    return 0;
}

// randomize
int rand_pm_addr(char *start, size_t size) {
    if (!start) return -1;

    static char rand_buf[1024];
    static bool initialized = false;
    
    if (!initialized) {
        for (int i = 0; i < 1024; i++) rand_buf[i] = rand() % 256;
        initialized = true;
    }
    size_t full_chunks = size / 1024;
    for (size_t i = 0; i < full_chunks; i++) memcpy(start + i*1024, rand_buf, 1024);
    size_t remaining = size % 1024;
    if (remaining > 0) memcpy(start + full_chunks*1024, rand_buf, remaining);

    return 0;
}

/**
 * @brief Clean up persistent memory resources.
 * @param map The persistent memory map object.
 */
void cleanup_pmem(struct pmem2_map* map) {
    if (map) {
        pmem2_map_delete(&map);
    }
}

/**
 * @brief Flush a range of memory using clflushopt.
 * @param addr Starting address of the memory range to flush.
 * @param len Length of the memory range to flush.
 */
inline void pm_flush(void* addr, size_t len) {
    // Flush the memory range using clflushopt
    char* p = (char*)addr;
    for (size_t i = 0; i < len; i += 64) { // 64-byte cache line size
        _mm_clflushopt(p + i);
    }
}

inline void pm_fence() {
    _mm_sfence();
}

/**
 * @brief Generate task buffers for parallel processing
 * @param k Number of data chunks
 * @param p Number of parity chunks 
 * @param len Length of each chunk in bytes
 * @param times Number of iterations/tasks to generate
 * @param start_addr Starting memory address for buffers
 * @return 3D char array pointer containing task buffers, NULL on failure
 *
 * This function allocates and initializes a 3D array structure for storing
 * memory addresses of data and parity chunks. The structure is optimized
 * for parallel processing with:
 * - First dimension: task iterations
 * - Second dimension: data + parity chunks (k + p)
 * - Third dimension: memory addresses for each chunk
 */
char ***generate_tasks(int k, int p, int len, long times, char *start_addr) {
    char ***data_pm = (char ***) malloc_aligned(sizeof(char **) * times + sizeof(char *) * (k + p) * times);
	if (data_pm == NULL) {
		printf("generate_tasks failed\n");
		return NULL;
	}
    char **data_pm_first = (char **)(data_pm + times);
    for (long i = 0; i < times; i++) {
        data_pm[i] = data_pm_first + (k + p) * i;
    }
    char *addr_tmp = start_addr;
    for (int j = 0; j < k + p; j++) {
        for (long i = 0; i < times; i++) {
            data_pm[i][j] = addr_tmp;
            addr_tmp += len;
        }
    }
    return data_pm;
}
void free_tasks(char ***tasks) {
    if (tasks != NULL)
        free(tasks);
}

/**
 * gen $times random numbers in [0, scope), maybe duplicate
 */
int *gen_random_index(int scope, int times) {
    int *order = (int *)malloc_aligned(times * sizeof(int));
    if (order == NULL) {
        printf("gen_random_index failed\n");
        return NULL;
    }
    for (int i = 0; i < times; i++) order[i] = rand() % scope;
    return order;
}
/**
 * gen times random numbers in [0, scope)
 */
int *gen_seq_index(int times) {
    int *order = (int *)malloc_aligned(times * sizeof(int));
    if (order == NULL) {
        printf("calloc failed\n");
        return NULL;
    }
    for (int i = 0; i < times; i++) order[i] = i;
    return order;
}

void record_pmwatch_data(char *fpath) {
#ifdef PMWATCH_INSERT
    char command[256];
    snprintf(command, sizeof(command), "ipmctl show -performance > %s", fpath);
    system(command);
    usleep(500000);
#endif
}

#endif // PM_H