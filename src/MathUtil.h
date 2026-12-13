#pragma once

// Small dependency-free matrix helpers. Matrices are row-major: m[row * 4 + col].
// "Column-vector convention" means clip = M * [x y z 1]^T.

#include <array>
#include <cmath>
#include <utility>

namespace MathUtil
{
	using Mat4 = std::array<double, 16>;

	inline Mat4 Transpose(const Mat4& a_m)
	{
		Mat4 t{};
		for (int r = 0; r < 4; ++r) {
			for (int c = 0; c < 4; ++c) {
				t[c * 4 + r] = a_m[r * 4 + c];
			}
		}
		return t;
	}

	// Gauss-Jordan with partial pivoting. Returns false if the matrix is singular.
	inline bool Invert(const Mat4& a_in, Mat4& a_out)
	{
		double a[4][8];
		for (int r = 0; r < 4; ++r) {
			for (int c = 0; c < 4; ++c) {
				a[r][c] = a_in[r * 4 + c];
				a[r][4 + c] = (r == c) ? 1.0 : 0.0;
			}
		}
		for (int col = 0; col < 4; ++col) {
			int    piv = col;
			double best = std::fabs(a[col][col]);
			for (int r = col + 1; r < 4; ++r) {
				if (std::fabs(a[r][col]) > best) {
					best = std::fabs(a[r][col]);
					piv = r;
				}
			}
			if (best < 1e-14) {
				return false;
			}
			if (piv != col) {
				for (int c = 0; c < 8; ++c) {
					std::swap(a[piv][c], a[col][c]);
				}
			}
			const double d = a[col][col];
			for (int c = 0; c < 8; ++c) {
				a[col][c] /= d;
			}
			for (int r = 0; r < 4; ++r) {
				if (r == col) {
					continue;
				}
				const double f = a[r][col];
				if (f != 0.0) {
					for (int c = 0; c < 8; ++c) {
						a[r][c] -= f * a[col][c];
					}
				}
			}
		}
		for (int r = 0; r < 4; ++r) {
			for (int c = 0; c < 4; ++c) {
				a_out[r * 4 + c] = a[r][4 + c];
			}
		}
		return true;
	}

	// Does world point p land in the middle of the screen with positive w?
	inline bool ProjectsToCenter(const Mat4& a_m, const double a_p[3], double a_tol)
	{
		const double x = a_m[0] * a_p[0] + a_m[1] * a_p[1] + a_m[2] * a_p[2] + a_m[3];
		const double y = a_m[4] * a_p[0] + a_m[5] * a_p[1] + a_m[6] * a_p[2] + a_m[7];
		const double w = a_m[12] * a_p[0] + a_m[13] * a_p[1] + a_m[14] * a_p[2] + a_m[15];
		if (w <= 1e-6) {
			return false;
		}
		return std::fabs(x / w) < a_tol && std::fabs(y / w) < a_tol;
	}

	// The camera's own world position and the world-space direction of each of its three local axes.
	struct CameraProbe
	{
		double pos[3];
		double axes[3][3];  // axes[k] = direction of local axis k in world space
	};

	// Figures out whether the stored world-to-camera matrix is column-vector (returns 0) or
	// needs transposing first (returns 1). Returns -1 if neither makes the camera's own forward
	// axis land in the middle of the screen, in which case the caller must not trust the matrix.
	inline int DetectOrientation(const Mat4& a_stored, const CameraProbe& a_cam)
	{
		for (int orient = 0; orient < 2; ++orient) {
			const Mat4 m = orient ? Transpose(a_stored) : a_stored;
			for (int k = 0; k < 3; ++k) {
				for (const double sign : { 1.0, -1.0 }) {
					bool ok = true;
					for (const double dist : { 100.0, 500.0 }) {
						const double p[3] = {
							a_cam.pos[0] + sign * dist * a_cam.axes[k][0],
							a_cam.pos[1] + sign * dist * a_cam.axes[k][1],
							a_cam.pos[2] + sign * dist * a_cam.axes[k][2]
						};
						if (!ProjectsToCenter(m, p, 0.02)) {
							ok = false;
							break;
						}
					}
					if (ok) {
						// A real camera matrix must also push points off to the side of the forward
						// axis away from the center. This weeds out accidental matches.
						const double mid[3] = {
							a_cam.pos[0] + sign * 300.0 * a_cam.axes[k][0],
							a_cam.pos[1] + sign * 300.0 * a_cam.axes[k][1],
							a_cam.pos[2] + sign * 300.0 * a_cam.axes[k][2]
						};
						for (int j = 0; j < 3 && ok; ++j) {
							if (j == k) {
								continue;
							}
							for (const double side : { 100.0, -100.0 }) {
								const double q[3] = {
									mid[0] + side * a_cam.axes[j][0],
									mid[1] + side * a_cam.axes[j][1],
									mid[2] + side * a_cam.axes[j][2]
								};
								if (ProjectsToCenter(m, q, 0.02)) {
									ok = false;
								}
							}
						}
					}
					if (ok) {
						return orient;
					}
				}
			}
		}
		return -1;
	}
}
