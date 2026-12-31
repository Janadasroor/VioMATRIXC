/*
 * VioSpice Bridge
 *
 * Copyright (c) 2026 Janadasroor Team
 *
 * This file is part of VioMATRIXC.
 * VioMATRIXC is licensed under the Modified BSD License.
 * See the COPYING file in the root directory for details.
 */

#include <stdlib.h>

#include <string.h>
#include <stdbool.h>
#include <strings.h>
#if !defined(_WIN32)
#include <pthread.h>
static pthread_mutex_t jit_registry_mutex = PTHREAD_MUTEX_INITIALIZER;
#define JIT_LOCK()   pthread_mutex_lock(&jit_registry_mutex)
#define JIT_UNLOCK() pthread_mutex_unlock(&jit_registry_mutex)
#else
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
static SRWLOCK jit_registry_lock = SRWLOCK_INIT;
#define JIT_LOCK()   AcquireSRWLockExclusive(&jit_registry_lock)
#define JIT_UNLOCK() ReleaseSRWLockExclusive(&jit_registry_lock)
#endif

#if defined(_WIN32) || defined(__CYGWIN__)
  #define VIOSPICE_ENGINE_API __declspec(dllexport)
#else
  #define VIOSPICE_ENGINE_API __attribute__((visibility("default")))
#endif

typedef double (*viospice_jit_func_t)(double t, const double* inputs);
typedef void (*viospice_jit_v2_func_t)(const char* block_id, double t, const double* inputs, double* output, double* jacobian);

typedef struct JITRegistryNode {
    char* block_id;
    viospice_jit_func_t func_ptr;
    viospice_jit_v2_func_t v2_func_ptr;
    struct JITRegistryNode* next;
} JITRegistryNode;

static JITRegistryNode* jit_registry_head = NULL;

static int jit_id_match(const char* s1, const char* s2) {
    if (!s1 || !s2) return 0;
    
    /* Strip quotes if present for comparison */
    char buf1[256];
    char buf2[256];
    const char *p1 = s1;
    const char *p2 = s2;
    
    if (*p1 == '\"') p1++;
    if (*p2 == '\"') p2++;
    
    strncpy(buf1, p1, 255);
    buf1[255] = '\0';
    strncpy(buf2, p2, 255);
    buf2[255] = '\0';
    
    size_t len1 = strlen(buf1);
    if (len1 > 0 && buf1[len1 - 1] == '\"') buf1[len1 - 1] = '\0';
    
    size_t len2 = strlen(buf2);
    if (len2 > 0 && buf2[len2 - 1] == '\"') buf2[len2 - 1] = '\0';
    
    return strcasecmp(buf1, buf2) == 0;
}

VIOSPICE_ENGINE_API
void ngSpice_RegisterJitLogic(const char* block_id, viospice_jit_func_t func_ptr) {
    if (!block_id) return;
    JIT_LOCK();
    JITRegistryNode* current = jit_registry_head;
    while (current != NULL) {
        if (jit_id_match(current->block_id, block_id)) {
            current->func_ptr = func_ptr;
            JIT_UNLOCK();
            return;
        }
        current = current->next;
    }
    JITRegistryNode* new_node = (JITRegistryNode*)malloc(sizeof(JITRegistryNode));
    if (new_node) {
        new_node->block_id = strdup(block_id);
        if (!new_node->block_id) {
            free(new_node);
            JIT_UNLOCK();
            return;
        }
        new_node->func_ptr = func_ptr;
        new_node->v2_func_ptr = NULL;
        new_node->next = jit_registry_head;
        jit_registry_head = new_node;
    }
    JIT_UNLOCK();
}

VIOSPICE_ENGINE_API
void ngSpice_RegisterJitLogicV2(const char* block_id, viospice_jit_v2_func_t func_ptr) {
    if (!block_id) return;
    JIT_LOCK();
    JITRegistryNode* current = jit_registry_head;
    while (current != NULL) {
        if (jit_id_match(current->block_id, block_id)) {
            current->v2_func_ptr = func_ptr;
            JIT_UNLOCK();
            return;
        }
        current = current->next;
    }
    JITRegistryNode* new_node = (JITRegistryNode*)malloc(sizeof(JITRegistryNode));
    if (new_node) {
        new_node->block_id = strdup(block_id);
        if (!new_node->block_id) {
            free(new_node);
            JIT_UNLOCK();
            return;
        }
        new_node->func_ptr = NULL;
        new_node->v2_func_ptr = func_ptr;
        new_node->next = jit_registry_head;
        jit_registry_head = new_node;
    }
    JIT_UNLOCK();
}

VIOSPICE_ENGINE_API
viospice_jit_func_t viospice_jit_lookup(const char* block_id) {
    if (!block_id) return NULL;
    JIT_LOCK();
    JITRegistryNode* current = jit_registry_head;
    while (current != NULL) {
        if (jit_id_match(current->block_id, block_id)) {
            viospice_jit_func_t fn = current->func_ptr;
            JIT_UNLOCK();
            return fn;
        }
        current = current->next;
    }
    JIT_UNLOCK();
    return NULL;
}

VIOSPICE_ENGINE_API
viospice_jit_v2_func_t viospice_jit_lookup_v2(const char* block_id) {
    if (!block_id) return NULL;
    JIT_LOCK();
    JITRegistryNode* current = jit_registry_head;
    while (current != NULL) {
        if (jit_id_match(current->block_id, block_id)) {
            viospice_jit_v2_func_t fn = current->v2_func_ptr;
            JIT_UNLOCK();
            return fn;
        }
        current = current->next;
    }
    JIT_UNLOCK();
    return NULL;
}
extern bool ft_intrpt;

VIOSPICE_ENGINE_API
bool ngSpice_IsPaused(void) {
    return ft_intrpt;
}
