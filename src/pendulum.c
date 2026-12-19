// pendulum.c - see pendulum.h. A planar n-link pendulum in joint angles: each link is a body of mass m and unit inertia
// hanging `length` below the previous one, with a torsion spring at the joint. Solving for angles keeps the links
// exactly connected at any stiffness, and a chain of four costs a 4x4 solve per step.
#include "pendulum.h"

void pendulum_reset(Pendulum* p, float input) {
    memset(p, 0, sizeof *p);
    p->root = p->smooth = input;
}
static void solve(float a[PEND_MAX_ARMS][PEND_MAX_ARMS + 1], int n) { // Gaussian elimination; the matrix is SPD
    for (int i = 0; i < n; i++) {
        float inv = 1.0f / maxf(a[i][i], 1e-6f);
        for (int k = i; k <= n; k++) a[i][k] *= inv;
        for (int j = 0; j < n; j++) {
            if (j == i) continue;
            float f = a[j][i];
            for (int k = i; k <= n; k++) a[j][k] -= f * a[i][k];
        }
    }
}
float pendulum_step(Pendulum* p, const PendArm* arms, int n, float input, float smooth_time, float dt) {
    n = mini(n, PEND_MAX_ARMS);
    if (!isfinite(input)) input = 0;
    if (p->n != n) { float s = p->smooth; pendulum_reset(p, s); p->n = n; }
    p->smooth = smooth_damp(p->smooth, input, &p->smooth_vel, smooth_time, dt);
    if (n == 0) { p->root = p->smooth; return p->root; }
    float len[PEND_MAX_ARMS], mass[PEND_MAX_ARMS];
    for (int i = 0; i < n; i++) { len[i] = maxf(arms[i].length, 0.5f) * 0.1f; mass[i] = maxf(arms[i].mass, 0.01f) * 10.0f; }
    int steps = mini(maxi((int)ceilf(dt * 240.0f), 1), 24);
    float h = dt / (float)steps, root_step = (p->smooth - p->root) / (float)steps;
    for (int s = 0; s < steps; s++) {
        float m[PEND_MAX_ARMS][PEND_MAX_ARMS + 1], sn[PEND_MAX_ARMS], cs[PEND_MAX_ARMS], below[PEND_MAX_ARMS];
        for (int i = 0; i < n; i++) { sn[i] = sinf(p->th[i]); cs[i] = cosf(p->th[i]); }
        float sum = 0;
        for (int i = n - 1; i >= 0; i--) { sum += mass[i]; below[i] = sum; }
        // M w' = tau. Damping and springs are taken implicitly, so stiff settings cannot blow up.
        for (int j = 0; j < n; j++) {
            float tau = 0, g = 0, drag_root = 0;
            for (int i = j; i < n; i++) { g += mass[i] * 98.1f * arms[i].gravity; drag_root += mass[i] * arms[i].drag * 10.0f; }
            tau -= g * len[j] * sn[j];
            tau -= drag_root * len[j] * cs[j] * root_step / h;
            for (int k = 0; k < n; k++) {
                float mu = below[maxi(j, k)] * len[j] * len[k];
                float cd = cs[j] * cs[k] + sn[j] * sn[k], sd = sn[j] * cs[k] - cs[j] * sn[k];
                float drag = 0;
                for (int i = maxi(j, k); i < n; i++) drag += mass[i] * arms[i].drag * 10.0f;
                m[j][k] = mu * cd + (j == k ? 1.0f : 0.0f);
                tau -= mu * sd * p->om[k] * p->om[k];
                m[j][k] += h * drag * len[j] * len[k] * cd;
                tau -= drag * len[j] * len[k] * cd * p->om[k];
            }
            m[j][n] = tau;
        }
        for (int j = 0; j < n; j++) { // joint j connects link j to j-1 (to the fixed top for 0)
            float k = arms[j].spring * 10.0f, c = arms[j].damping * 10.0f;
            float a = p->th[j] - (j ? p->th[j - 1] : 0), w = p->om[j] - (j ? p->om[j - 1] : 0);
            float f = -(k * (a + h * w) + c * w), d = h * c + h * h * k;
            m[j][n] += f;
            m[j][j] += d;
            if (j) { m[j - 1][n] -= f; m[j - 1][j - 1] += d; m[j][j - 1] -= d; m[j - 1][j] -= d; }
        }
        solve(m, n);
        for (int i = 0; i < n; i++) p->om[i] = clampf(p->om[i] + h * m[i][n], -60, 60);
        if (root_step != 0) { // moving the top by a step swings the links at once, without leaving speed behind
            for (int j = 0; j < n; j++) {
                for (int k = 0; k < n; k++) m[j][k] = below[maxi(j, k)] * len[j] * len[k] * (cs[j] * cs[k] + sn[j] * sn[k]) + (j == k ? 1.0f : 0.0f);
                m[j][n] = -below[j] * len[j] * cs[j] * root_step;
            }
            solve(m, n);
            for (int i = 0; i < n; i++) p->th[i] += m[i][n];
        }
        for (int i = 0; i < n; i++) p->th[i] = clampf(p->th[i] + h * p->om[i], -3.0f, 3.0f);
        p->root += root_step;
    }
    float x = p->root;
    for (int i = 0; i < n; i++) x += len[i] * sinf(p->th[i]);
    if (!isfinite(x)) { pendulum_reset(p, 0); p->n = n; return 0; }
    return x;
}
