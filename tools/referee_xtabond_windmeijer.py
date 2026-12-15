# An independent referee for  xtabond, twostep robust  (v1.6.105): the
# estimator written again in numpy, with D = d b2 / d b1 taken by finite
# differences (src/panel2.c has it in closed form).  Data: block q1 of
# tools/compare/compare.do.  Run:  python3 tools/referee_xtabond_windmeijer.py
# Test 112 prints its two corrected standard errors.
import numpy as np
N, T = 100, 8
n = np.arange(1, N*T+1, dtype=np.int64)
idv = np.ceil(n/8).astype(np.int64)
t = n - 8*(idv-1)
a = ((idv*idv*7919 + idv*104729) % 1009)/1009 - .5
x = ((n*n*7907 + n*104723) % 997)/997 - .5
e = ((n*n*7901 + n*104717) % 991)/991 - .5
y = a + x + e
for s in range(2, 9):
    m = t == s
    y[m] = .5*y[np.where(m)[0]-1] + x[m] + a[m] + e[m]
Y = y.reshape(N, T); X = x.reshape(N, T)
# differenced equation for t = 3..8:  D.y_t = g D.y_{t-1} + b D.x_t + D.e_t
# instruments: y_{t-2}, ..., y_1 for each t (one column for each pair), and D.x
ncol_gmm = sum(range(1, 7))            # 1+2+...+6 = 21
L = ncol_gmm + 1
Zs, dys, dXs = [], [], []
H = 2*np.eye(6) - np.eye(6, k=1) - np.eye(6, k=-1)
for i in range(N):
    Zi = np.zeros((6, L)); c = 0
    for r, tt in enumerate(range(3, 9)):
        for lag in range(tt-2, 0, -1):         # y at times tt-2 ... 1
            Zi[r, c] = Y[i, lag-1]; c += 1
        Zi[r, L-1] = X[i, tt-1] - X[i, tt-2]
    dy = Y[i, 2:] - Y[i, 1:-1]
    dX = np.column_stack([Y[i, 1:-1] - Y[i, :-2], X[i, 2:] - X[i, 1:-1]])
    Zs.append(Zi); dys.append(dy); dXs.append(dX)
ZX = sum(Z.T @ D for Z, D in zip(Zs, dXs)); Zy = sum(Z.T @ d for Z, d in zip(Zs, dys))
A1 = sum(Z.T @ H @ Z for Z in Zs); W1 = np.linalg.inv(A1)
M1 = ZX.T @ W1 @ ZX; M1i = np.linalg.inv(M1)
b1 = M1i @ ZX.T @ W1 @ Zy
def S_of(b):
    return sum(np.outer(Z.T @ (d - D @ b), Z.T @ (d - D @ b)) for Z, d, D in zip(Zs, dys, dXs))
def b2_of(b):
    W = np.linalg.inv(S_of(b)); return np.linalg.solve(ZX.T @ W @ ZX, ZX.T @ W @ Zy)
S1 = S_of(b1); W2 = np.linalg.inv(S1)
V2 = np.linalg.inv(ZX.T @ W2 @ ZX); b2 = V2 @ ZX.T @ W2 @ Zy
V1 = M1i @ ZX.T @ W1 @ S1 @ W1 @ ZX @ M1i
D = np.zeros((2, 2))
for k in range(2):
    h = 1e-6; bp = b1.copy(); bm = b1.copy(); bp[k] += h; bm[k] -= h
    D[:, k] = (b2_of(bp) - b2_of(bm))/(2*h)
Vc = V2 + D @ V2 + V2 @ D.T + D @ V1 @ D.T
print("instruments", L)
print("b1   %.12f %.12f" % tuple(b1))
print("b2   %.12f %.12f" % tuple(b2))
print("se2  %.12f %.12f   (conventional)" % tuple(np.sqrt(np.diag(V2))))
print("seWC %.12f %.12f   (Windmeijer)" % tuple(np.sqrt(np.diag(Vc))))
print("D\n", D)
