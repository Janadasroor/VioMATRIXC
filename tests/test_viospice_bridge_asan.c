int ft_intrpt = 0;

#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>

typedef double (*viospice_jit_func_t)(double t, const double *inputs);
typedef void (*viospice_jit_v2_func_t)(const char *id, double t, const double *inputs, double *out, double *jac);

extern void ngSpice_RegisterJitLogic(const char *block_id, viospice_jit_func_t fn);
extern void ngSpice_RegisterJitLogicV2(const char *block_id, viospice_jit_v2_func_t fn);
extern viospice_jit_func_t viospice_jit_lookup(const char *block_id);
extern viospice_jit_v2_func_t viospice_jit_lookup_v2(const char *block_id);

static double dummy_v1(double t, const double *in) { (void)t; return in ? in[0] : 0.0; }
static void dummy_v2(const char *id, double t, const double *in, double *out, double *jac) {
    (void)id; (void)t; (void)in;
    if (out) *out = 1.25;
    if (jac) jac[0] = 0.0;
}

static void *worker(void *arg) {
    int tid = *(int *)arg;
    char name[64];
    for (int i = 0; i < 200; i++) {
        snprintf(name, sizeof(name), "block_%d_%d", tid, i % 16);
        ngSpice_RegisterJitLogic(name, dummy_v1);
        ngSpice_RegisterJitLogicV2(name, dummy_v2);
        assert(viospice_jit_lookup(name) == dummy_v1);
        assert(viospice_jit_lookup_v2(name) == dummy_v2);
    }
    return NULL;
}

int main(void) {
    /* NULL safety */
    ngSpice_RegisterJitLogic(NULL, dummy_v1);
    ngSpice_RegisterJitLogicV2(NULL, dummy_v2);
    assert(viospice_jit_lookup(NULL) == NULL);
    assert(viospice_jit_lookup_v2(NULL) == NULL);

    /* Quote-stripping & case-insensitive match */
    ngSpice_RegisterJitLogic("\"MyBlock\"", dummy_v1);
    assert(viospice_jit_lookup("myblock") == dummy_v1);
    assert(viospice_jit_lookup("\"MYBLOCK\"") == dummy_v1);

    /* Concurrent register/lookup stress under ASan + UBSan */
    pthread_t th[4];
    int ids[4] = {0, 1, 2, 3};
    for (int i = 0; i < 4; i++) {
        assert(pthread_create(&th[i], NULL, worker, &ids[i]) == 0);
    }
    for (int i = 0; i < 4; i++) {
        assert(pthread_join(th[i], NULL) == 0);
    }
    /* Long (>255-byte) distinct block IDs sharing a prefix must not collide. */
    char long_a[300], long_b[300];
    memset(long_a, 'a', 280);
    memset(long_b, 'a', 280);
    strcpy(long_a + 280, "_alpha");
    strcpy(long_b + 280, "_beta");
    ngSpice_RegisterJitLogicV2(long_a, dummy_v2);
    assert(viospice_jit_lookup_v2(long_a) == (void *)dummy_v2);
    assert(viospice_jit_lookup_v2(long_b) == NULL);

    printf("viospice_bridge ASan/UBSan test PASSED\n");
    return 0;
}
