#include "ngspice/cm.h"
extern void cm_viospice_jit_block(Mif_Private_t *);
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#ifndef _WIN32
#include <dlfcn.h>
#endif
#include <stdlib.h>
#include <string.h>
#include <math.h>

/* Synchronized ABI: (double time, const double* inputs) */
typedef double (*viospice_jit_func_t)(double t, const double* inputs);
/* V2 ABI: (const char* id, double time, const double* inputs, double* output, double* jacobian) */
typedef void (*viospice_jit_v2_func_t)(const char* id, double t, const double* inputs, double* output, double* jacobian);

/* Resolve viospice_jit_lookup at runtime so we don't need import libs. */
#ifdef _WIN32
#include <windows.h>
static INIT_ONCE g_jit_lookup_once = INIT_ONCE_STATIC_INIT;
static void* (*g_real_lookup)(const char*) = NULL;
static void* (*g_real_lookup_v2)(const char*) = NULL;
static BOOL CALLBACK jit_lookup_init_cb(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once; (void)param; (void)ctx;
    HMODULE mod = GetModuleHandleA("libngspice.dll");
    if (mod) {
        g_real_lookup = (void* (*)(const char*))GetProcAddress(mod, "viospice_jit_lookup");
        g_real_lookup_v2 = (void* (*)(const char*))GetProcAddress(mod, "viospice_jit_lookup_v2");
    }
    return TRUE;
}
static void jit_lookup_ensure_init(void) {
    InitOnceExecuteOnce(&g_jit_lookup_once, jit_lookup_init_cb, NULL, NULL);
}
#else
#include <dlfcn.h>
#include <pthread.h>
#ifndef RTLD_DEFAULT
#define RTLD_DEFAULT ((void *) 0)
#endif
static pthread_once_t g_jit_lookup_once = PTHREAD_ONCE_INIT;
static void* (*g_real_lookup)(const char*) = NULL;
static void* (*g_real_lookup_v2)(const char*) = NULL;
static void jit_lookup_init_cb(void) {
#ifdef RTLD_NOLOAD
    void* handle = dlopen("libngspice.so", RTLD_LAZY | RTLD_LOCAL | RTLD_NOLOAD);
#else
    void* handle = NULL;
#endif
    if (handle) {
        g_real_lookup = (void* (*)(const char*))dlsym(handle, "viospice_jit_lookup");
        g_real_lookup_v2 = (void* (*)(const char*))dlsym(handle, "viospice_jit_lookup_v2");
        dlclose(handle);
    }
    if (!g_real_lookup) g_real_lookup = (void* (*)(const char*))dlsym(RTLD_DEFAULT, "viospice_jit_lookup");
    if (!g_real_lookup_v2) g_real_lookup_v2 = (void* (*)(const char*))dlsym(RTLD_DEFAULT, "viospice_jit_lookup_v2");
}
static void jit_lookup_ensure_init(void) {
    (void)pthread_once(&g_jit_lookup_once, jit_lookup_init_cb);
}
#endif
static void* viospice_jit_lookup(const char* block_id) {
    jit_lookup_ensure_init();
    return g_real_lookup ? g_real_lookup(block_id) : NULL;
}
static void* viospice_jit_lookup_v2(const char* block_id) {
    jit_lookup_ensure_init();
    return g_real_lookup_v2 ? g_real_lookup_v2(block_id) : NULL;
}

void cm_viospice_jit_block(Mif_Private_t *mif_private) {
    int i, size;
    double stack_in[64];
    double stack_jac[64];
    double *inputs = stack_in;
    double *jacobian = stack_jac;
    int heap_in = 0, heap_jac = 0;
    const char *block_id;
    viospice_jit_func_t jit_func;
    viospice_jit_v2_func_t jit_v2_func;
    double base_output;
    int has_partial;

    if (!mif_private || !mif_private->conn || !mif_private->conn[1] ||
        !mif_private->conn[1]->port || !mif_private->conn[1]->port[0]) {
        return;
    }
    if (!mif_private->conn[0] || !mif_private->conn[0]->port) {
        mif_private->conn[1]->port[0]->output.rvalue = 0.0;
        return;
    }
    size = mif_private->conn[0]->size;
    if (size <= 0) {
        mif_private->conn[1]->port[0]->output.rvalue = 0.0;
        return;
    }

    if (size > 64) {
        inputs = (double *) malloc((size_t)size * sizeof(double));
        if (!inputs) {
            mif_private->conn[1]->port[0]->output.rvalue = 0.0;
            return;
        }
        heap_in = 1;
    }

    for (i = 0; i < size; i++) {
        inputs[i] = mif_private->conn[0]->port[i] ? mif_private->conn[0]->port[i]->input.rvalue : 0.0;
    }

    has_partial = (mif_private && mif_private->conn && mif_private->conn[1] &&
                   mif_private->conn[1]->port && mif_private->conn[1]->port[0] &&
                   mif_private->conn[1]->port[0]->partial &&
                   mif_private->conn[1]->port[0]->partial[0].port);

    if (mif_private->param && mif_private->param[0] && !mif_private->param[0]->is_null &&
        mif_private->param[0]->element && mif_private->param[0]->element[0].svalue) {
        block_id = mif_private->param[0]->element[0].svalue;
    } else {
        block_id = "default";
    }

    /* Try V2 first (analytic Jacobian) */
    jit_v2_func = (viospice_jit_v2_func_t)viospice_jit_lookup_v2(block_id);
    if (jit_v2_func) {
        if (size > 64) {
            jacobian = (double *) malloc((size_t)size * sizeof(double));
            if (!jacobian) {
                mif_private->conn[1]->port[0]->output.rvalue = 0.0;
                if (heap_in) free(inputs);
                return;
            }
            heap_jac = 1;
        }
        base_output = 0.0;
        memset(jacobian, 0, (size_t)size * sizeof(double));
        jit_v2_func(block_id, mif_private->circuit.time, (const double*)inputs, &base_output, jacobian);

        mif_private->conn[1]->port[0]->output.rvalue = isfinite(base_output) ? base_output : 0.0;
        if (has_partial) {
            for (i = 0; i < size; i++) {
                 mif_private->conn[1]->port[0]->partial[0].port[i] = isfinite(jacobian[i]) ? jacobian[i] : 0.0;
            }
        }
        if (heap_jac) free(jacobian);
        if (heap_in) free(inputs);
        return;
    }

    /* Fallback to V1 (numerical perturbation) */
    jit_func = (viospice_jit_func_t)viospice_jit_lookup(block_id);

    if (jit_func) {
        base_output = jit_func(mif_private->circuit.time, (const double*)inputs);
        if (!isfinite(base_output)) {
            mif_private->conn[1]->port[0]->output.rvalue = 0.0;
            if (has_partial) {
                for (i = 0; i < size; i++) {
                     mif_private->conn[1]->port[0]->partial[0].port[i] = 0.0;
                }
            }
        } else {
            mif_private->conn[1]->port[0]->output.rvalue = base_output;
            if (has_partial) {
                for (i = 0; i < size; i++) {
                    double saved = inputs[i];
                    if (!isfinite(saved)) {
                        mif_private->conn[1]->port[0]->partial[0].port[i] = 0.0;
                        continue;
                    }
                    double delta = 1e-6 * fmax(1.0, fabs(saved));
                    double f_plus, f_minus, deriv = 0.0;

                    inputs[i] = saved + delta;
                    f_plus = jit_func(mif_private->circuit.time, (const double*)inputs);
                    inputs[i] = saved - delta;
                    f_minus = jit_func(mif_private->circuit.time, (const double*)inputs);
                    inputs[i] = saved;

                    if (isfinite(f_plus) && isfinite(f_minus)) {
                        deriv = (f_plus - f_minus) / (2.0 * delta);
                    } else if (isfinite(f_plus)) {
                        deriv = (f_plus - base_output) / delta;
                    } else if (isfinite(f_minus)) {
                        deriv = (base_output - f_minus) / delta;
                    }
                     mif_private->conn[1]->port[0]->partial[0].port[i] = isfinite(deriv) ? deriv : 0.0;
                }
            }
        }
    } else {
        mif_private->conn[1]->port[0]->output.rvalue = 0.0;
        if (has_partial) {
            for (i = 0; i < size; i++) {
                 mif_private->conn[1]->port[0]->partial[0].port[i] = 0.0;
            }
        }
    }

    if (heap_in) free(inputs);
}
