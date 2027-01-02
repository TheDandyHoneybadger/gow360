#ifndef E360_MATRIX_H
#define E360_MATRIX_H

#include <math.h>

// Column-major, as the shaders read a mat4. Right-handed, y up, and depth from 0 near to 1 far.
typedef struct {
	float m[16];
} Matrix;

typedef struct {
	float x, y, z;
} Vec;

static inline float dot(Vec a, Vec b)
{
	return a.x * b.x + a.y * b.y + a.z * b.z;
}

static inline Vec cross(Vec a, Vec b)
{
	return (Vec){ a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
}

static inline Vec normal(Vec a)
{
	const float k = 1.0f / sqrtf(dot(a, a));
	return (Vec){ a.x * k, a.y * k, a.z * k };
}

static inline Matrix multiply(const Matrix *a, const Matrix *b)
{
	Matrix p;
	for (int column = 0; column < 4; column++)
		for (int row = 0; row < 4; row++) {
			float sum = 0;
			for (int k = 0; k < 4; k++)
				sum += a->m[k * 4 + row] * b->m[column * 4 + k];
			p.m[column * 4 + row] = sum;
		}
	return p;
}

static inline Matrix look_at(Vec eye, Vec target, Vec up)
{
	const Vec back = normal((Vec){ eye.x - target.x, eye.y - target.y, eye.z - target.z });
	const Vec right = normal(cross(up, back)), top = cross(back, right);
	return (Matrix){ { right.x, top.x, back.x, 0, right.y, top.y, back.y, 0, right.z, top.z, back.z, 0, -dot(right, eye),
		-dot(top, eye), -dot(back, eye), 1 } };
}

static inline Matrix perspective(float focal, float aspect, float near_z, float far_z)
{
	const float k = far_z / (near_z - far_z);
	return (Matrix){ { focal / aspect, 0, 0, 0, 0, focal, 0, 0, 0, 0, k, -1, 0, 0, near_z * k, 0 } };
}

static inline Matrix orthographic(float half, float near_z, float far_z)
{
	const float k = 1.0f / (near_z - far_z);
	return (Matrix){ { 1 / half, 0, 0, 0, 0, 1 / half, 0, 0, 0, 0, k, 0, 0, 0, near_z * k, 1 } };
}

static inline void transform(const Matrix *m, Vec p, float out[4])
{
	for (int row = 0; row < 4; row++)
		out[row] = m->m[row] * p.x + m->m[4 + row] * p.y + m->m[8 + row] * p.z + m->m[12 + row];
}

// The view's sides, near and far, each ax + by + cz + d >= 0 inside, of unit normal, so spheres test against them.
typedef struct {
	float plane[6][4];
} Frustum;

static inline Frustum frustum(const Matrix *m)
{
	Frustum f;
	for (int i = 0; i < 6; i++) {
		const int row = i < 4 ? i / 2 : 2;
		const float sign = i & 1 ? -1.0f : 1.0f;
		for (int c = 0; c < 4; c++)
			f.plane[i][c] = (i == 4 ? 0.0f : m->m[c * 4 + 3]) + sign * m->m[c * 4 + row];
		const float *const p = f.plane[i];
		const float k = 1.0f / sqrtf(p[0] * p[0] + p[1] * p[1] + p[2] * p[2] + 1e-20f);
		for (int c = 0; c < 4; c++)
			f.plane[i][c] *= k;
	}
	return f;
}

static inline bool sees(const Frustum *f, float x, float y, float z, float radius)
{
	for (int i = 0; i < 6; i++) {
		const float *const p = f->plane[i];
		if (p[0] * x + p[1] * y + p[2] * z + p[3] < -radius)
			return false;
	}
	return true;
}

// Whether the sphere, or the shadow it drags along by down, reaches into the view.
static inline bool sees_shadow(const Frustum *f, float x, float y, float z, float radius, Vec down)
{
	for (int i = 0; i < 6; i++) {
		const float *const p = f->plane[i];
		const float here = p[0] * x + p[1] * y + p[2] * z + p[3];
		const float there = here + p[0] * down.x + p[1] * down.y + p[2] * down.z;
		if ((here > there ? here : there) < -radius)
			return false;
	}
	return true;
}

#endif
