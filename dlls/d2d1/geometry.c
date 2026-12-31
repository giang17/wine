/*
 * Copyright 2015 Henri Verbeet for CodeWeavers
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include "d2d1_private.h"
#include <float.h>

WINE_DEFAULT_DEBUG_CHANNEL(d2d);

#define D2D_FIGURE_FLAG_CLOSED          0x00000001u
#define D2D_FIGURE_FLAG_HOLLOW          0x00000002u

#define D2D_CDT_EDGE_FLAG_FREED         0x80000000u
#define D2D_CDT_EDGE_FLAG_CUT           0x40000000u
#define D2D_CDT_EDGE_FLAG_VISITED(r)    (1u << (r))

#define D2D_FP_EPS (1.0f / (1 << FLT_MANT_DIG))

static const D2D1_MATRIX_3X2_F identity =
{{{
    1.0f, 0.0f,
    0.0f, 1.0f,
    0.0f, 0.0f,
}}};

enum d2d_cdt_edge_next
{
    D2D_EDGE_NEXT_ORIGIN = 0,
    D2D_EDGE_NEXT_ROT = 1,
    D2D_EDGE_NEXT_SYM = 2,
    D2D_EDGE_NEXT_TOR = 3,
};

enum d2d_vertex_type
{
    D2D_VERTEX_TYPE_NONE,
    D2D_VERTEX_TYPE_LINE,
    D2D_VERTEX_TYPE_BEZIER,
    D2D_VERTEX_TYPE_SPLIT_BEZIER,
    D2D_VERTEX_TYPE_END,
};

struct d2d_segment_idx
{
    size_t figure_idx;
    size_t vertex_idx;
    size_t control_idx;
};

enum d2d_segment_type
{
    D2D_SEGMENT_TYPE_BEZIERS = 0,
    D2D_SEGMENT_TYPE_QUADRATIC_BEZIERS,
    D2D_SEGMENT_TYPE_LINES,
    D2D_SEGMENT_TYPE_ARCS,
};

struct d2d_segment
{
    uint32_t type;
    uint32_t flags;
    uint32_t count;
};

struct d2d_segment_beziers
{
    uint32_t type;
    uint32_t flags;
    uint32_t count;
    D2D1_BEZIER_SEGMENT segments[1];
};

struct d2d_segment_quadratic_beziers
{
    uint32_t type;
    uint32_t flags;
    uint32_t count;
    D2D1_QUADRATIC_BEZIER_SEGMENT segments[1];
};

struct d2d_segment_lines
{
    uint32_t type;
    uint32_t flags;
    uint32_t count;
    D2D1_POINT_2F points[1];
};

struct d2d_segment_arcs
{
    uint32_t type;
    uint32_t flags;
    uint32_t count;
    D2D1_ARC_SEGMENT segments[1];
};

struct d2d_figure
{
    D2D1_POINT_2F *vertices;
    size_t vertices_size;
    enum d2d_vertex_type *vertex_types;
    size_t vertex_types_size;
    size_t vertex_count;

    D2D1_POINT_2F *bezier_controls;
    size_t bezier_controls_size;
    size_t bezier_control_count;

    D2D1_POINT_2F *original_bezier_controls;
    size_t original_bezier_controls_size;
    size_t original_bezier_control_count;

    D2D1_RECT_F bounds;
    unsigned int flags;

    struct
    {
        uint8_t *data;
        size_t size;
        size_t capacity;

        size_t current;
        size_t count;
    } segments;
};

static struct d2d_segment *d2d_figure_get_current_segment(struct d2d_figure *figure)
{
    if (!figure->segments.data)
        return NULL;

    return (struct d2d_segment *)(figure->segments.data + figure->segments.current);
}

static size_t d2d_figure_get_segment_data_size(enum d2d_segment_type type)
{
    if (type == D2D_SEGMENT_TYPE_BEZIERS) return sizeof(D2D1_BEZIER_SEGMENT);
    if (type == D2D_SEGMENT_TYPE_QUADRATIC_BEZIERS) return sizeof(D2D1_QUADRATIC_BEZIER_SEGMENT);
    if (type == D2D_SEGMENT_TYPE_LINES) return sizeof(D2D1_POINT_2F);
    return sizeof(D2D1_ARC_SEGMENT);
}

static bool d2d_figure_new_segment(struct d2d_geometry *geometry, enum d2d_segment_type type,
        const void *data, unsigned int count)
{
    struct d2d_figure *figure = &geometry->u.path.figures[geometry->u.path.figure_count - 1];
    size_t element_size = d2d_figure_get_segment_data_size(type);
    unsigned int segment_flags = geometry->u.path.segment_flags;
    size_t segment_size, size;
    struct d2d_segment *segment;

    /* Guard the size math against overflow: on the 32-bit (i386 PE) build
     * size_t is 32-bit, so a pathological count could wrap to an undersized
     * allocation and OOB on replay. */
    if (count > (SIZE_MAX - sizeof(struct d2d_segment)) / element_size)
        return false;
    segment_size = element_size * count;
    size = segment_size + sizeof(struct d2d_segment);

    if (!d2d_array_reserve((void **)&figure->segments.data, &figure->segments.capacity,
            figure->segments.size + size, 1))
    {
        return false;
    }
    figure->segments.current = figure->segments.size;
    figure->segments.size += size;
    ++figure->segments.count;

    segment = d2d_figure_get_current_segment(figure);
    segment->type = type;
    segment->flags = segment_flags;
    segment->count = count;
    memcpy(segment + 1, data, segment_size);

    return true;
}

static bool d2d_figure_append_segment_data(struct d2d_geometry *geometry,
        enum d2d_segment_type type, const void *data, unsigned int count)
{
    struct d2d_figure *figure = &geometry->u.path.figures[geometry->u.path.figure_count - 1];
    size_t element_size = d2d_figure_get_segment_data_size(type);
    size_t size;
    struct d2d_segment *segment;

    /* Same overflow guard as d2d_figure_new_segment (32-bit PE size_t wrap). */
    if (count > SIZE_MAX / element_size)
        return false;
    size = element_size * count;

    if (!d2d_array_reserve((void **)&figure->segments.data, &figure->segments.capacity,
            figure->segments.size + size, 1))
    {
        return false;
    }
    segment = d2d_figure_get_current_segment(figure);

    memcpy(figure->segments.data + figure->segments.size, data, size);
    figure->segments.size += size;
    segment->count += count;

    return true;
}

static bool d2d_figure_add_segment_data(struct d2d_geometry *geometry,
        enum d2d_segment_type type, const void *data, unsigned int count)
{
    struct d2d_figure *figure = &geometry->u.path.figures[geometry->u.path.figure_count - 1];
    struct d2d_segment *current = d2d_figure_get_current_segment(figure);
    unsigned int segment_flags = geometry->u.path.segment_flags;

    /* Nothing to add: a zero count would reach a memcpy() with size 0 and a
     * possibly-NULL source (e.g. AddLines(NULL, 0)), which is C UB even for
     * n == 0. */
    if (!count)
        return true;

    if (!current || current->flags != segment_flags || current->type != type)
        return d2d_figure_new_segment(geometry, type, data, count);

    return d2d_figure_append_segment_data(geometry, type, data, count);
}

static bool d2d_figure_add_bezier_segments(struct d2d_geometry *geometry,
        const D2D1_BEZIER_SEGMENT *segments, UINT32 count)
{
    return d2d_figure_add_segment_data(geometry, D2D_SEGMENT_TYPE_BEZIERS, segments, count);
}

static bool d2d_figure_add_quadratic_bezier_segments(struct d2d_geometry *geometry,
        const D2D1_QUADRATIC_BEZIER_SEGMENT *segments, UINT32 count)
{
    return d2d_figure_add_segment_data(geometry, D2D_SEGMENT_TYPE_QUADRATIC_BEZIERS, segments, count);
}

static bool d2d_figure_add_line_segments(struct d2d_geometry *geometry,
        const D2D1_POINT_2F *points, UINT32 count)
{
    return d2d_figure_add_segment_data(geometry, D2D_SEGMENT_TYPE_LINES, points, count);
}

static bool d2d_figure_add_arc_segment(struct d2d_geometry *geometry, const D2D1_ARC_SEGMENT *arc)
{
    return d2d_figure_add_segment_data(geometry, D2D_SEGMENT_TYPE_ARCS, arc, 1);
}

struct d2d_cdt_edge_ref
{
    size_t idx;
    enum d2d_cdt_edge_next r;
};

struct d2d_cdt_edge
{
    struct d2d_cdt_edge_ref next[4];
    size_t vertex[2];
    unsigned int flags;
};

struct d2d_cdt
{
    struct d2d_cdt_edge *edges;
    size_t edges_size;
    size_t edge_count;
    size_t free_edge;

    const D2D1_POINT_2F *vertices;
    size_t vertex_count;

    /* For each vertex the edge d2d_cdt_insert_segments() starts from: the
     * one with the lowest index that has the vertex as origin, in its
     * forward orientation if both do. NULL outside that function. */
    struct d2d_cdt_edge_ref *vertex_edge;
};

struct d2d_geometry_intersection
{
    size_t figure_idx;
    size_t vertex_idx;
    size_t control_idx;
    float t;
    D2D1_POINT_2F p;
};

struct d2d_geometry_intersections
{
    struct d2d_geometry_intersection *intersections;
    size_t intersections_size;
    size_t intersection_count;
};

struct d2d_fp_two_vec2
{
    float x[2];
    float y[2];
};

struct d2d_fp_fin
{
    float *now, *other;
    size_t length;
};

static void d2d_curve_vertex_set(struct d2d_curve_vertex *b,
        const D2D1_POINT_2F *p, float u, float v, float sign)
{
    b->position = *p;
    b->texcoord.u = u;
    b->texcoord.v = v;
    b->texcoord.sign = sign;
}

static void d2d_face_set(struct d2d_face *f, UINT32 v0, UINT32 v1, UINT32 v2)
{
    f->v[0] = v0;
    f->v[1] = v1;
    f->v[2] = v2;
}

static void d2d_outline_vertex_set(struct d2d_outline_vertex *v, float x, float y,
        float prev_x, float prev_y, float next_x, float next_y)
{
    d2d_point_set(&v->position, x, y);
    d2d_point_set(&v->prev, prev_x, prev_y);
    d2d_point_set(&v->next, next_x, next_y);
}

static void d2d_curve_outline_vertex_set(struct d2d_curve_outline_vertex *a, const D2D1_POINT_2F *position,
        const D2D1_POINT_2F *p0, const D2D1_POINT_2F *p1, const D2D1_POINT_2F *p2,
        float prev_x, float prev_y, float next_x, float next_y)
{
    a->position = *position;
    a->p0 = *p0;
    a->p1 = *p1;
    a->p2 = *p2;
    d2d_point_set(&a->prev, prev_x, prev_y);
    d2d_point_set(&a->next, next_x, next_y);
}

static void d2d_fp_two_sum(float *out, float a, float b)
{
    float a_virt, a_round, b_virt, b_round;

    out[1] = a + b;
    b_virt = out[1] - a;
    a_virt = out[1] - b_virt;
    b_round = b - b_virt;
    a_round = a - a_virt;
    out[0] = a_round + b_round;
}

static void d2d_fp_fast_two_sum(float *out, float a, float b)
{
    float b_virt;

    out[1] = a + b;
    b_virt = out[1] - a;
    out[0] = b - b_virt;
}

static void d2d_fp_two_two_sum(float *out, const float *a, const float *b)
{
    float sum[2];

    d2d_fp_two_sum(out, a[0], b[0]);
    d2d_fp_two_sum(sum, a[1], out[1]);
    d2d_fp_two_sum(&out[1], sum[0], b[1]);
    d2d_fp_two_sum(&out[2], sum[1], out[2]);
}

static void d2d_fp_two_diff_tail(float *out, float a, float b, float x)
{
    float a_virt, a_round, b_virt, b_round;

    b_virt = a - x;
    a_virt = x + b_virt;
    b_round = b_virt - b;
    a_round = a - a_virt;
    *out = a_round + b_round;
}

static void d2d_fp_two_two_diff(float *out, const float *a, const float *b)
{
    float sum[2], diff;

    diff = a[0] - b[0];
    d2d_fp_two_diff_tail(out, a[0], b[0], diff);
    d2d_fp_two_sum(sum, a[1], diff);
    diff = sum[0] - b[1];
    d2d_fp_two_diff_tail(&out[1], sum[0], b[1], diff);
    d2d_fp_two_sum(&out[2], sum[1], diff);
}

static void d2d_fp_split(float *out, float a)
{
    float a_big, c;

    c = a * ((1 << (FLT_MANT_DIG / 2)) + 1.0f);
    a_big = c - a;
    out[1] = c - a_big;
    out[0] = a - out[1];
}

static void d2d_fp_two_product_presplit(float *out, float a, float b, const float *b_split)
{
    float a_split[2], err1, err2, err3;

    out[1] = a * b;
    d2d_fp_split(a_split, a);
    err1 = out[1] - (a_split[1] * b_split[1]);
    err2 = err1 - (a_split[0] * b_split[1]);
    err3 = err2 - (a_split[1] * b_split[0]);
    out[0] = (a_split[0] * b_split[0]) - err3;
}

static void d2d_fp_two_product(float *out, float a, float b)
{
    float b_split[2];

    d2d_fp_split(b_split, b);
    d2d_fp_two_product_presplit(out, a, b, b_split);
}

static void d2d_fp_square(float *out, float a)
{
    float a_split[2], err1, err2;

    out[1] = a * a;
    d2d_fp_split(a_split, a);
    err1 = out[1] - (a_split[1] * a_split[1]);
    err2 = err1 - ((a_split[1] + a_split[1]) * a_split[0]);
    out[0] = (a_split[0] * a_split[0]) - err2;
}

static float d2d_fp_estimate(float *a, size_t len)
{
    float out = a[0];
    size_t idx = 1;

    while (idx < len)
        out += a[idx++];

    return out;
}

static void d2d_fp_fast_expansion_sum_zeroelim(float *out, size_t *out_len,
        const float *a, size_t a_len, const float *b, size_t b_len)
{
    float sum[2], q;
    size_t a_idx, b_idx, out_idx;

    a_idx = b_idx = 0;
    if ((b[b_idx] > a[a_idx]) == (b[b_idx] > -a[a_idx]))
        q = a[a_idx++];
    else
        q = b[b_idx++];
    out_idx = 0;
    if (a_idx < a_len && b_idx < b_len)
    {
        if ((b[b_idx] > a[a_idx]) == (b[b_idx] > -a[a_idx]))
            d2d_fp_fast_two_sum(sum, a[a_idx++], q);
        else
            d2d_fp_fast_two_sum(sum, b[b_idx++], q);
        if (sum[0] != 0.0f)
            out[out_idx++] = sum[0];
        q = sum[1];
        while (a_idx < a_len && b_idx < b_len)
        {
            if ((b[b_idx] > a[a_idx]) == (b[b_idx] > -a[a_idx]))
                d2d_fp_two_sum(sum, q, a[a_idx++]);
            else
                d2d_fp_two_sum(sum, q, b[b_idx++]);
            if (sum[0] != 0.0f)
                out[out_idx++] = sum[0];
            q = sum[1];
        }
    }
    while (a_idx < a_len)
    {
        d2d_fp_two_sum(sum, q, a[a_idx++]);
        if (sum[0] != 0.0f)
            out[out_idx++] = sum[0];
        q = sum[1];
    }
    while (b_idx < b_len)
    {
        d2d_fp_two_sum(sum, q, b[b_idx++]);
        if (sum[0] != 0.0f)
            out[out_idx++] = sum[0];
        q = sum[1];
    }
    if (q != 0.0f || !out_idx)
        out[out_idx++] = q;

    *out_len = out_idx;
}

static void d2d_fp_scale_expansion_zeroelim(float *out, size_t *out_len, const float *a, size_t a_len, float b)
{
    float product[2], sum[2], b_split[2], q[2], a_curr;
    size_t a_idx, out_idx;

    d2d_fp_split(b_split, b);
    d2d_fp_two_product_presplit(q, a[0], b, b_split);
    out_idx = 0;
    if (q[0] != 0.0f)
        out[out_idx++] = q[0];
    for (a_idx = 1; a_idx < a_len; ++a_idx)
    {
        a_curr = a[a_idx];
        d2d_fp_two_product_presplit(product, a_curr, b, b_split);
        d2d_fp_two_sum(sum, q[1], product[0]);
        if (sum[0] != 0.0f)
            out[out_idx++] = sum[0];
        d2d_fp_fast_two_sum(q, product[1], sum[1]);
        if (q[0] != 0.0f)
            out[out_idx++] = q[0];
    }
    if (q[1] != 0.0f || !out_idx)
        out[out_idx++] = q[1];

    *out_len = out_idx;
}

static void d2d_point_subtract(D2D1_POINT_2F *out,
        const D2D1_POINT_2F *a, const D2D1_POINT_2F *b)
{
    out->x = a->x - b->x;
    out->y = a->y - b->y;
}

static void d2d_point_scale(D2D1_POINT_2F *p, float scale)
{
    p->x *= scale;
    p->y *= scale;
}

static void d2d_point_lerp(D2D1_POINT_2F *out,
        const D2D1_POINT_2F *a, const D2D1_POINT_2F *b, float t)
{
    out->x = a->x * (1.0f - t) + b->x * t;
    out->y = a->y * (1.0f - t) + b->y * t;
}

static void d2d_point_calculate_bezier(D2D1_POINT_2F *out, const D2D1_POINT_2F *p0,
        const D2D1_POINT_2F *p1, const D2D1_POINT_2F *p2, float t)
{
    float t_c = 1.0f - t;

    out->x = t_c * (t_c * p0->x + t * p1->x) + t * (t_c * p1->x + t * p2->x);
    out->y = t_c * (t_c * p0->y + t * p1->y) + t * (t_c * p1->y + t * p2->y);
}

static float d2d_point_length(const D2D1_POINT_2F *p)
{
    return sqrtf(d2d_point_dot(p, p));
}

static void d2d_point_normalise(D2D1_POINT_2F *p)
{
    float l;

    if ((l = d2d_point_length(p)) != 0.0f)
        d2d_point_scale(p, 1.0f / l);
}

static BOOL d2d_vertex_type_is_bezier(enum d2d_vertex_type t)
{
    return (t == D2D_VERTEX_TYPE_BEZIER || t == D2D_VERTEX_TYPE_SPLIT_BEZIER);
}

static BOOL d2d_vertex_type_is_split_bezier(enum d2d_vertex_type t)
{
    return t == D2D_VERTEX_TYPE_SPLIT_BEZIER;
}

/* This implementation is based on the paper "Adaptive Precision
 * Floating-Point Arithmetic and Fast Robust Geometric Predicates" and
 * associated (Public Domain) code by Jonathan Richard Shewchuk. */
static float d2d_point_ccw(const D2D1_POINT_2F *a, const D2D1_POINT_2F *b, const D2D1_POINT_2F *c)
{
    static const float err_bound_result = (3.0f + 8.0f * D2D_FP_EPS) * D2D_FP_EPS;
    static const float err_bound_a = (3.0f + 16.0f * D2D_FP_EPS) * D2D_FP_EPS;
    static const float err_bound_b = (2.0f + 12.0f * D2D_FP_EPS) * D2D_FP_EPS;
    static const float err_bound_c = (9.0f + 64.0f * D2D_FP_EPS) * D2D_FP_EPS * D2D_FP_EPS;
    float det_d[16], det_c2[12], det_c1[8], det_b[4], temp4[4], temp2a[2], temp2b[2], abxacy[2], abyacx[2];
    size_t det_d_len, det_c2_len, det_c1_len;
    float det, det_sum, err_bound;
    struct d2d_fp_two_vec2 ab, ac;

    ab.x[1] = b->x - a->x;
    ab.y[1] = b->y - a->y;
    ac.x[1] = c->x - a->x;
    ac.y[1] = c->y - a->y;

    abxacy[1] = ab.x[1] * ac.y[1];
    abyacx[1] = ab.y[1] * ac.x[1];
    det = abxacy[1] - abyacx[1];

    if (abxacy[1] > 0.0f)
    {
        if (abyacx[1] <= 0.0f)
            return det;
        det_sum = abxacy[1] + abyacx[1];
    }
    else if (abxacy[1] < 0.0f)
    {
        if (abyacx[1] >= 0.0f)
            return det;
        det_sum = -abxacy[1] - abyacx[1];
    }
    else
    {
        return det;
    }

    err_bound = err_bound_a * det_sum;
    if (det >= err_bound || -det >= err_bound)
        return det;

    d2d_fp_two_product(abxacy, ab.x[1], ac.y[1]);
    d2d_fp_two_product(abyacx, ab.y[1], ac.x[1]);
    d2d_fp_two_two_diff(det_b, abxacy, abyacx);

    det = d2d_fp_estimate(det_b, 4);
    err_bound = err_bound_b * det_sum;
    if (det >= err_bound || -det >= err_bound)
        return det;

    d2d_fp_two_diff_tail(&ab.x[0], b->x, a->x, ab.x[1]);
    d2d_fp_two_diff_tail(&ab.y[0], b->y, a->y, ab.y[1]);
    d2d_fp_two_diff_tail(&ac.x[0], c->x, a->x, ac.x[1]);
    d2d_fp_two_diff_tail(&ac.y[0], c->y, a->y, ac.y[1]);

    if (ab.x[0] == 0.0f && ab.y[0] == 0.0f && ac.x[0] == 0.0f && ac.y[0] == 0.0f)
        return det;

    err_bound = err_bound_c * det_sum + err_bound_result * fabsf(det);
    det += (ab.x[1] * ac.y[0] + ac.y[1] * ab.x[0]) - (ab.y[1] * ac.x[0] + ac.x[1] * ab.y[0]);
    if (det >= err_bound || -det >= err_bound)
        return det;

    d2d_fp_two_product(temp2a, ab.x[0], ac.y[1]);
    d2d_fp_two_product(temp2b, ab.y[0], ac.x[1]);
    d2d_fp_two_two_diff(temp4, temp2a, temp2b);
    d2d_fp_fast_expansion_sum_zeroelim(det_c1, &det_c1_len, det_b, 4, temp4, 4);

    d2d_fp_two_product(temp2a, ab.x[1], ac.y[0]);
    d2d_fp_two_product(temp2b, ab.y[1], ac.x[0]);
    d2d_fp_two_two_diff(temp4, temp2a, temp2b);
    d2d_fp_fast_expansion_sum_zeroelim(det_c2, &det_c2_len, det_c1, det_c1_len, temp4, 4);

    d2d_fp_two_product(temp2a, ab.x[0], ac.y[0]);
    d2d_fp_two_product(temp2b, ab.y[0], ac.x[0]);
    d2d_fp_two_two_diff(temp4, temp2a, temp2b);
    d2d_fp_fast_expansion_sum_zeroelim(det_d, &det_d_len, det_c2, det_c2_len, temp4, 4);

    return det_d[det_d_len - 1];
}

/* Determine whether the point q is within the given tolerance of the line
 * segment defined by p0 and p1, with the given stroke width and transform.
 * Note that we don't care about the tolerance with respect to end-points or
 * joins here; those are handled separately. */
static BOOL d2d_point_on_line_segment(const D2D1_POINT_2F *q, const D2D1_POINT_2F *p0,
        const D2D1_POINT_2F *p1, const D2D1_MATRIX_3X2_F *transform, float stroke_width, float tolerance)
{
    D2D1_POINT_2F v_n, v_p, v_q, v_r;
    float l;

    d2d_point_subtract(&v_p, p1, p0);
    if ((l = d2d_point_length(&v_p)) == 0.0f)
        return FALSE;

    /* After (shear) transformation, the line segment is a parallelogram
     * defined by p⃑' and n⃑':
     *
     *   p⃑ = P₁ - P₀
     *   n⃑ = wp̂⟂
     *   p⃑' = p⃑T
     *   n⃑' = n⃑T */
    l = stroke_width / l;
    d2d_point_set(&v_r, transform->_31, transform->_32);
    d2d_point_transform(&v_n, transform, -v_p.y * l, v_p.x * l);
    d2d_point_subtract(&v_n, &v_n, &v_r);
    d2d_point_transform(&v_p, transform, v_p.x, v_p.y);
    d2d_point_subtract(&v_p, &v_p, &v_r);

    /* Decompose the vector q⃑ = Q - P₀T into a linear combination of
     * p⃑' and n⃑':
     *
     *   lq⃑ = xp⃑' + yn⃑' */
    d2d_point_transform(&v_q, transform, p0->x, p0->y);
    d2d_point_subtract(&v_q, q, &v_q);
    l = v_p.x * v_n.y - v_p.y * v_n.x;
    v_r.x = v_q.x * v_n.y - v_q.y * v_n.x;
    v_r.y = v_q.x * v_p.y - v_q.y * v_p.x;

    if (l < 0.0f)
    {
        l *= -1.0f;
        v_r.x *= -1.0f;
    }

    /* Check where Q projects onto p⃑'. */
    if (v_r.x < 0.0f || v_r.x > l)
        return FALSE;

    /* Check where Q projects onto n⃑'. */
    if (fabs(v_r.y) < l)
        return TRUE;

    /* Q lies outside the segment. Check whether the distance to the edge is
     * within the tolerance.
     *
     *   P₀' = P₀T + n⃑'
     *   q⃑' = Q - P₀'
     *      = q⃑ - n⃑'
     *
     * The distance is then q⃑' · p̂'⟂. */

    if (v_r.y > 0.0f)
        d2d_point_scale(&v_n, -1.0f);
    d2d_point_subtract(&v_q, &v_q, &v_n);

    /* Check where Q projects onto p⃑' + n⃑'. */
    l = d2d_point_dot(&v_q, &v_p);
    if (l < 0.0f || l > d2d_point_dot(&v_p, &v_p))
        return FALSE;

    v_n.x = -v_p.y;
    v_n.y = v_p.x;
    d2d_point_normalise(&v_n);

    return fabsf(d2d_point_dot(&v_q, &v_n)) < tolerance;
}

/* Approximate the Bézier segment with a (wide) line segment. If the point
 * lies outside the approximation, we're done. If the width of the
 * approximation is less than the tolerance and the point lies inside, we're
 * also done. If neither of those is the case, we subdivide the Bézier segment
 * and try again. */
static BOOL d2d_point_on_bezier_segment(const D2D1_POINT_2F *q, const D2D1_POINT_2F *p0,
        const D2D1_BEZIER_SEGMENT *b, const D2D1_MATRIX_3X2_F *transform, float stroke_width, float tolerance)
{
    float d1, d2, d3, d4, d, l, m, w, w2;
    D2D1_POINT_2F t[7], start, end, v_p;
    D2D1_BEZIER_SEGMENT b0, b1;

    m = 1.0f;
    w = stroke_width * 0.5f;

    d2d_point_subtract(&v_p, &b->point3, p0);
    /* If the endpoints coincide, use the line through the control points as
     * the direction vector. That choice is somewhat arbitrary; other choices
     * with tighter error bounds exist. */
    if ((l = d2d_point_dot(&v_p, &v_p)) == 0.0f)
    {
        d2d_point_subtract(&v_p, &b->point2, &b->point1);
        /* If the control points also coincide, the curve is in fact a line. */
        if ((l = d2d_point_dot(&v_p, &v_p)) == 0.0f)
        {
            d2d_point_subtract(&v_p, &b->point1, p0);
            end.x = p0->x + 0.75f * v_p.x;
            end.y = p0->y + 0.75f * v_p.y;

            return d2d_point_on_line_segment(q, p0, &end, transform, w, tolerance);
        }
        m = 0.0f;
    }
    l = sqrtf(l);
    d2d_point_scale(&v_p, 1.0f / l);
    m *= l;

    /* Calculate the width w2 of the approximation. */

    end.x = p0->x + v_p.x;
    end.y = p0->y + v_p.y;
    /* Here, d1 and d2 are the maximum (signed) distance of the control points
     * from the line through the start and end points. */
    d1 = d2d_point_ccw(p0, &end, &b->point1);
    d2 = d2d_point_ccw(p0, &end, &b->point2);
    /* It can be shown that if the control points of a cubic Bézier curve lie
     * on the same side of the line through the endpoints, the distance of the
     * curve itself to that line will be within 3/4 of the distance of the
     * control points to that line; if the control points lie on opposite
     * sides, that distance will be within 4/9 of the distance of the
     * corresponding control point. We're taking that as a given here. */
    if (d1 * d2 > 0.0f)
    {
        d1 *= 0.75f;
        d2 *= 0.75f;
    }
    else
    {
        d1 = (d1 * 4.0f) / 9.0f;
        d2 = (d2 * 4.0f) / 9.0f;
    }
    w2 = max(fabsf(d1), fabsf(d2));

    /* Project the control points onto the line through the endpoints of the
     * curve. We will use these to calculate the endpoints of the
     * approximation. */
    d2d_point_subtract(&t[1], &b->point1, p0);
    d1 = d2d_point_dot(&v_p, &t[1]);
    d2d_point_subtract(&t[2], &b->point2, p0);
    d2 = d2d_point_dot(&v_p, &t[2]);

    /* Calculate the start point of the approximation. Like further above, the
     * actual curve is somewhat closer to the endpoints than the control
     * points are. */
    d = min(min(d1, d2), 0);
    if (d1 * d2 > 0.0f)
        d *= 0.75f;
    else
        d = (d * 4.0f) / 9.0f;
    /* Account for the stroke width and tolerance around the endpoints by
     * adjusting the endpoints here. This matters because there are no joins
     * in the original geometry for the places where we subdivide the original
     * curve. We do this here because it's easy; alternatively we could
     * explicitly test for this when subdividing the curve further below. */
    d -= min(w + tolerance, w2);
    start.x = p0->x + d * v_p.x;
    start.y = p0->y + d * v_p.y;

    /* Calculate the end point of the approximation. */
    d1 -= m;
    d2 -= m;
    d = max(max(d1, d2), 0);
    if (d1 * d2 > 0.0f)
        d = m + d * 0.75f;
    else
        d = m + (d * 4.0f) / 9.0f;
    d += min(w2, w + tolerance);
    end.x = p0->x + d * v_p.x;
    end.y = p0->y + d * v_p.y;

    /* Calculate the error bounds of the approximation. We do this in
     * transformed space because we need these to be relative to the given
     * tolerance. */

    d2d_point_transform(&t[0], transform, p0->x, p0->y);
    d2d_point_transform(&t[1], transform, b->point1.x, b->point1.y);
    d2d_point_transform(&t[2], transform, b->point2.x, b->point2.y);
    d2d_point_transform(&t[3], transform, b->point3.x, b->point3.y);
    d2d_point_transform(&t[4], transform, start.x, start.y);
    d2d_point_transform(&t[5], transform, end.x, end.y);

    d2d_point_subtract(&t[6], &t[5], &t[4]);
    l = d2d_point_length(&t[6]);
    /* Here, d1 and d2 are the maximum (signed) distance of the control points
     * from the line through the start and end points. */
    d1 = d2d_point_ccw(&t[4], &t[5], &t[1]) / l;
    d2 = d2d_point_ccw(&t[4], &t[5], &t[2]) / l;
    if (d1 * d2 > 0.0f)
    {
        d1 *= 0.75f;
        d2 *= 0.75f;
    }
    else
    {
        d1 = (d1 * 4.0f) / 9.0f;
        d2 = (d2 * 4.0f) / 9.0f;
    }
    l = max(max(d1, d2), 0) - min(min(d1, d2), 0);

    /* d3 and d4 are the (unsigned) distance of the endpoints of the
     * approximation from the original endpoints. */
    d2d_point_subtract(&t[6], &t[4], &t[0]);
    d3 = d2d_point_length(&t[6]);
    d2d_point_subtract(&t[6], &t[5], &t[3]);
    d4 = d2d_point_length(&t[6]);
    l = max(max(d3, d4), l);

    /* If the error of the approximation is less than the tolerance, and Q
     * lies on the approximation, the distance of Q to the stroked curve is
     * definitely within the tolerance. */
    if (l <= tolerance && d2d_point_on_line_segment(q, &start, &end, transform, w, tolerance - l))
        return TRUE;
    /* On the other hand, if the distance of Q to the stroked curve is more
     * than the sum of the tolerance and d, the distance of Q to the stroked
     * curve can't possibly be within the tolerance. */
    if (!d2d_point_on_line_segment(q, &start, &end, transform, w + w2, tolerance))
        return FALSE;

    /* Subdivide the curve. Note that simply splitting the segment in half
     * here works and is easy, but may not be optimal. We could potentially
     * reduce the number of iterations we need to do by splitting based on
     * curvature or segment length. */
    d2d_point_lerp(&t[0], &b->point1, &b->point2, 0.5f);

    b1.point3 = b->point3;
    d2d_point_lerp(&b1.point2, &b->point3, &b->point2, 0.5f);
    d2d_point_lerp(&b1.point1, &t[0], &b1.point2, 0.5f);

    d2d_point_lerp(&b0.point1, p0, &b->point1, 0.5f);
    d2d_point_lerp(&b0.point2, &t[0], &b0.point1, 0.5f);
    d2d_point_lerp(&b0.point3, &b0.point2, &b1.point1, 0.5f);

    return d2d_point_on_bezier_segment(q, p0, &b0, transform, stroke_width, tolerance)
            || d2d_point_on_bezier_segment(q, &b0.point3, &b1, transform, stroke_width, tolerance);
}

static void d2d_rect_union(D2D1_RECT_F *l, const D2D1_RECT_F *r)
{
    l->left   = min(l->left, r->left);
    l->top    = min(l->top, r->top);
    l->right  = max(l->right, r->right);
    l->bottom = max(l->bottom, r->bottom);
}

static BOOL d2d_rect_check_overlap(const D2D_RECT_F *p, const D2D_RECT_F *q)
{
    return p->left < q->right && p->top < q->bottom && p->right > q->left && p->bottom > q->top;
}

static void d2d_rect_get_bezier_bounds(D2D_RECT_F *bounds, const D2D1_POINT_2F *p0,
        const D2D1_POINT_2F *p1, const D2D1_POINT_2F *p2)
{
    D2D1_POINT_2F p;
    float root;

    bounds->left = p0->x;
    bounds->top = p0->y;
    bounds->right = p0->x;
    bounds->bottom = p0->y;

    d2d_rect_expand(bounds, p2);

    /* f(t) = (1 - t)²P₀ + 2(1 - t)tP₁ + t²P₂
     * f'(t) = 2(1 - t)(P₁ - P₀) + 2t(P₂ - P₁)
     *       = 2(P₂ - 2P₁ + P₀)t + 2(P₁ - P₀)
     *
     * f'(t) = 0
     * t = (P₀ - P₁) / (P₂ - 2P₁ + P₀) */
    root = (p0->x - p1->x) / (p2->x - 2.0f * p1->x + p0->x);
    if (root > 0.0f && root < 1.0f)
    {
        d2d_point_calculate_bezier(&p, p0, p1, p2, root);
        d2d_rect_expand(bounds, &p);
    }

    root = (p0->y - p1->y) / (p2->y - 2.0f * p1->y + p0->y);
    if (root > 0.0f && root < 1.0f)
    {
        d2d_point_calculate_bezier(&p, p0, p1, p2, root);
        d2d_rect_expand(bounds, &p);
    }
}

static void d2d_rect_get_bezier_segment_bounds(D2D_RECT_F *bounds, const D2D1_POINT_2F *p0,
        const D2D1_POINT_2F *p1, const D2D1_POINT_2F *p2, float start, float end)
{
    D2D1_POINT_2F q[3], r[2];

    d2d_point_lerp(&r[0], p0, p1, start);
    d2d_point_lerp(&r[1], p1, p2, start);
    d2d_point_lerp(&q[0], &r[0], &r[1], start);

    end = (end - start) / (1.0f - start);
    d2d_point_lerp(&q[1], &q[0], &r[1], end);
    d2d_point_lerp(&r[0], &r[1], p2, end);
    d2d_point_lerp(&q[2], &q[1], &r[0], end);

    d2d_rect_get_bezier_bounds(bounds, &q[0], &q[1], &q[2]);
}

static BOOL d2d_figure_insert_vertex(struct d2d_figure *figure, size_t idx, D2D1_POINT_2F vertex)
{
    if (!d2d_array_reserve((void **)&figure->vertices, &figure->vertices_size,
            figure->vertex_count + 1, sizeof(*figure->vertices)))
    {
        ERR("Failed to grow vertices array.\n");
        return FALSE;
    }

    if (!d2d_array_reserve((void **)&figure->vertex_types, &figure->vertex_types_size,
            figure->vertex_count + 1, sizeof(*figure->vertex_types)))
    {
        ERR("Failed to grow vertex types array.\n");
        return FALSE;
    }

    memmove(&figure->vertices[idx + 1], &figure->vertices[idx],
            (figure->vertex_count - idx) * sizeof(*figure->vertices));
    memmove(&figure->vertex_types[idx + 1], &figure->vertex_types[idx],
            (figure->vertex_count - idx) * sizeof(*figure->vertex_types));
    figure->vertices[idx] = vertex;
    figure->vertex_types[idx] = D2D_VERTEX_TYPE_NONE;
    d2d_rect_expand(&figure->bounds, &vertex);
    ++figure->vertex_count;
    return TRUE;
}

static bool d2d_figure_add_vertex(struct d2d_figure *figure, D2D1_POINT_2F vertex)
{
    size_t last = figure->vertex_count - 1;

    if (figure->vertex_count && figure->vertex_types[last] == D2D_VERTEX_TYPE_LINE
            && !memcmp(&figure->vertices[last], &vertex, sizeof(vertex)))
        return true;

    if (!d2d_array_reserve((void **)&figure->vertices, &figure->vertices_size,
            figure->vertex_count + 1, sizeof(*figure->vertices)))
    {
        ERR("Failed to grow vertices array.\n");
        return false;
    }

    if (!d2d_array_reserve((void **)&figure->vertex_types, &figure->vertex_types_size,
            figure->vertex_count + 1, sizeof(*figure->vertex_types)))
    {
        ERR("Failed to grow vertex types array.\n");
        return false;
    }

    figure->vertices[figure->vertex_count] = vertex;
    figure->vertex_types[figure->vertex_count] = D2D_VERTEX_TYPE_NONE;
    d2d_rect_expand(&figure->bounds, &vertex);
    ++figure->vertex_count;
    return true;
}

static BOOL d2d_figure_insert_bezier_controls(struct d2d_figure *figure,
        size_t idx, size_t count, const D2D1_POINT_2F *p)
{
    if (!d2d_array_reserve((void **)&figure->bezier_controls, &figure->bezier_controls_size,
            figure->bezier_control_count + count, sizeof(*figure->bezier_controls)))
    {
        ERR("Failed to grow bezier controls array.\n");
        return FALSE;
    }

    memmove(&figure->bezier_controls[idx + count], &figure->bezier_controls[idx],
            (figure->bezier_control_count - idx) * sizeof(*figure->bezier_controls));
    memcpy(&figure->bezier_controls[idx], p, count * sizeof(*figure->bezier_controls));
    figure->bezier_control_count += count;

    return TRUE;
}

static BOOL d2d_figure_add_bezier_controls(struct d2d_figure *figure, size_t count, const D2D1_POINT_2F *p)
{
    if (!d2d_array_reserve((void **)&figure->bezier_controls, &figure->bezier_controls_size,
            figure->bezier_control_count + count, sizeof(*figure->bezier_controls)))
    {
        ERR("Failed to grow bezier controls array.\n");
        return FALSE;
    }

    memcpy(&figure->bezier_controls[figure->bezier_control_count], p, count * sizeof(*figure->bezier_controls));
    figure->bezier_control_count += count;

    return TRUE;
}

static BOOL d2d_figure_add_original_bezier_controls(struct d2d_figure *figure, size_t count, const D2D1_POINT_2F *p)
{
    if (!d2d_array_reserve((void **)&figure->original_bezier_controls, &figure->original_bezier_controls_size,
            figure->original_bezier_control_count + count, sizeof(*figure->original_bezier_controls)))
    {
        ERR("Failed to grow cubic Bézier controls array.\n");
        return FALSE;
    }

    memcpy(&figure->original_bezier_controls[figure->original_bezier_control_count],
            p, count * sizeof(*figure->original_bezier_controls));
    figure->original_bezier_control_count += count;

    return TRUE;
}

/* Reducing a cubic Bézier to the quadratic that shares its end points places the
 * quadratic control at (3 * (p1 + p2) - (p0 + p3)) / 4. The deviation that leaves
 * is exactly |p3 - 3 * p2 + 3 * p1 - p0| / (12 * sqrt(3)) - the third difference of
 * the control points times a constant - and it is signed, so a quadratic cannot
 * follow a cubic through an inflection at all: an S shaped curve reduces to an arc.
 *
 * Subdividing the cubic first and reducing each piece separately fixes both, because
 * de Casteljau subdivision into n pieces scales the third difference by 1 / n^3.
 * That cube root is what keeps the piece count small even for very large curves. */
#define D2D_BEZIER_REDUCTION_DEVIATION 0.0481125f
/* The quadratics are rendered as curves and the world transform is applied after
 * this, so the error budget here has to be tighter than a flattening tolerance
 * would be; a tenth of it costs only cbrt(10) times as many pieces. */
#define D2D_BEZIER_REDUCTION_TOLERANCE D2D1_DEFAULT_FLATTENING_TOLERANCE
/* Bounds the pathological cases; a curve big enough to need this is already far
 * outside anything the rest of the pipeline handles gracefully. */
#define D2D_BEZIER_MAX_QUADRATICS 32

static void d2d_cubic_bezier_reduce(D2D1_POINT_2F *control, const D2D1_POINT_2F *p)
{
    control->x = (p[1].x + p[2].x) * 0.75f - (p[0].x + p[3].x) * 0.25f;
    control->y = (p[1].y + p[2].y) * 0.75f - (p[0].y + p[3].y) * 0.25f;
}

/* Split a cubic Bézier at t into the piece before t and the piece after it. Either
 * output may alias the input, which is what lets a caller peel pieces off the front
 * of a curve in place. */
static void d2d_cubic_bezier_split(D2D1_POINT_2F *before, D2D1_POINT_2F *after,
        const D2D1_POINT_2F *p, float t)
{
    D2D1_POINT_2F p0 = p[0], p3 = p[3], a, b, c, d, e, f;

    d2d_point_lerp(&a, &p[0], &p[1], t);
    d2d_point_lerp(&b, &p[1], &p[2], t);
    d2d_point_lerp(&c, &p[2], &p[3], t);
    d2d_point_lerp(&d, &a, &b, t);
    d2d_point_lerp(&e, &b, &c, t);
    d2d_point_lerp(&f, &d, &e, t);

    before[0] = p0; before[1] = a; before[2] = d; before[3] = f;
    after[0] = f; after[1] = e; after[2] = c; after[3] = p3;
}

static unsigned int d2d_cubic_bezier_quadratic_count(const D2D1_POINT_2F *p)
{
    float deviation, count, turn = 1.0f, t0x, t0y, t1x, t1y, l0, l1;
    D2D1_POINT_2F e;

    e.x = p[3].x - 3.0f * p[2].x + 3.0f * p[1].x - p[0].x;
    e.y = p[3].y - 3.0f * p[2].y + 3.0f * p[1].y - p[0].y;
    deviation = sqrtf(e.x * e.x + e.y * e.y) * D2D_BEZIER_REDUCTION_DEVIATION;

    /* The deviation is measured in geometry units, which say nothing about
     * pixels once the geometry is scaled up, and a single quadratic through a
     * quarter circle lies up to 1.1 % of the radius inside it (0.14 px on a
     * 13 px ring, as a stroke drawn under Scale 2 showed). Give a curve at
     * least one piece per 45 degrees of turn between its end tangents, which
     * halves that error for every fourth piece and does not depend on units. */
    t0x = p[1].x - p[0].x;
    t0y = p[1].y - p[0].y;
    t1x = p[3].x - p[2].x;
    t1y = p[3].y - p[2].y;
    l0 = sqrtf(t0x * t0x + t0y * t0y);
    l1 = sqrtf(t1x * t1x + t1y * t1y);
    if (l0 > 0.0f && l1 > 0.0f)
        turn = ceilf(acosf(max(-1.0f, min(1.0f, (t0x * t1x + t0y * t1y) / (l0 * l1)))) / (float)(M_PI / 4.0) - 1e-3f);

    /* Negated so that a deviation that is not a number ends up with one piece. */
    if (!(deviation > D2D_BEZIER_REDUCTION_TOLERANCE))
        count = 1.0f;
    else
        count = ceilf(powf(deviation / D2D_BEZIER_REDUCTION_TOLERANCE, 1.0f / 3.0f));
    if (turn > count)
        count = turn;
    if (count >= (float)D2D_BEZIER_MAX_QUADRATICS)
        return D2D_BEZIER_MAX_QUADRATICS;

    return count < 1.0f ? 1 : count;
}

struct d2d_quadratic_bezier
{
    D2D1_POINT_2F p0, control, p2;
};

/* Express a cubic Bézier as a chain of quadratics, subdividing it as far as the
 * tolerance requires. Returns the number written; the caller provides room for
 * D2D_BEZIER_MAX_QUADRATICS of them. */
static unsigned int d2d_cubic_bezier_to_quadratics(const D2D1_POINT_2F *p,
        struct d2d_quadratic_bezier *quadratics)
{
    D2D1_POINT_2F cubic[4], piece[4];
    unsigned int count, i;

    memcpy(cubic, p, sizeof(cubic));
    count = d2d_cubic_bezier_quadratic_count(cubic);

    for (i = 0; i < count; ++i)
    {
        /* Peel the next piece off the front of what is left of the curve. The
         * last piece is the remainder, so its end point stays bit exact. */
        if (i + 1 < count)
            d2d_cubic_bezier_split(piece, cubic, cubic, 1.0f / (float)(count - i));
        else
            memcpy(piece, cubic, sizeof(piece));

        quadratics[i].p0 = piece[0];
        d2d_cubic_bezier_reduce(&quadratics[i].control, piece);
        quadratics[i].p2 = piece[3];
    }

    return count;
}

static bool d2d_figure_add_beziers(struct d2d_figure *figure, const D2D1_BEZIER_SEGMENT *beziers,
        UINT32 count)
{
    struct d2d_quadratic_bezier quadratics[D2D_BEZIER_MAX_QUADRATICS];
    unsigned int i, j, quadratic_count;
    D2D1_POINT_2F cubic[4];

    for (i = 0; i < count; ++i)
    {
        D2D1_RECT_F bezier_bounds;

        if (!d2d_figure_add_original_bezier_controls(figure, 1, &beziers[i].point1)
                || !d2d_figure_add_original_bezier_controls(figure, 1, &beziers[i].point2))
        {
            return false;
        }

        cubic[0] = figure->vertices[figure->vertex_count - 1];
        cubic[1] = beziers[i].point1;
        cubic[2] = beziers[i].point2;
        cubic[3] = beziers[i].point3;
        quadratic_count = d2d_cubic_bezier_to_quadratics(cubic, quadratics);

        for (j = 0; j < quadratic_count; ++j)
        {
            /* Only the first piece opens the segment the application added. The
             * others are marked as splits, which is the same thing the tessellator
             * does when it subdivides a quadratic - Simplify(), Widen(), the dash
             * and outline code all skip those and keep seeing one cubic per
             * segment, with its original control points. */
            figure->vertex_types[figure->vertex_count - 1] = j ? D2D_VERTEX_TYPE_SPLIT_BEZIER
                    : D2D_VERTEX_TYPE_BEZIER;

            d2d_rect_get_bezier_bounds(&bezier_bounds, &quadratics[j].p0,
                    &quadratics[j].control, &quadratics[j].p2);

            if (!d2d_figure_add_bezier_controls(figure, 1, &quadratics[j].control))
                return false;

            if (!d2d_figure_add_vertex(figure, quadratics[j].p2))
                return false;

            d2d_rect_union(&figure->bounds, &bezier_bounds);
        }
    }

    return true;
}

static bool d2d_figure_add_quadratic_beziers(struct d2d_figure *figure,
        const D2D1_QUADRATIC_BEZIER_SEGMENT *beziers, UINT32 bezier_count)
{
    unsigned int i;

    for (i = 0; i < bezier_count; ++i)
    {
        D2D1_RECT_F bezier_bounds;
        D2D1_POINT_2F p[2];

        /* Construct a cubic curve. */
        d2d_point_lerp(&p[0], &figure->vertices[figure->vertex_count - 1], &beziers[i].point1, 2.0f / 3.0f);
        d2d_point_lerp(&p[1], &beziers[i].point2, &beziers[i].point1, 2.0f / 3.0f);
        if (!d2d_figure_add_original_bezier_controls(figure, 2, p))
            return false;

        d2d_rect_get_bezier_bounds(&bezier_bounds, &figure->vertices[figure->vertex_count - 1],
                &beziers[i].point1, &beziers[i].point2);

        figure->vertex_types[figure->vertex_count - 1] = D2D_VERTEX_TYPE_BEZIER;
        if (!d2d_figure_add_bezier_controls(figure, 1, &beziers[i].point1))
            return false;

        if (!d2d_figure_add_vertex(figure, beziers[i].point2))
            return false;

        d2d_rect_union(&figure->bounds, &bezier_bounds);
    }

    return true;
}

static bool d2d_figure_add_lines(struct d2d_figure *figure, const D2D1_POINT_2F *points,
        UINT32 count)
{
    unsigned int i;

    for (i = 0; i < count; ++i)
    {
        figure->vertex_types[figure->vertex_count - 1] = D2D_VERTEX_TYPE_LINE;
        if (!d2d_figure_add_vertex(figure, points[i]))
            return false;
    }

    return true;
}

static bool d2d_arc_check_radius(float halfchord2, float fuzz2, float *radius)
{
    bool accept = !(*radius * *radius <= halfchord2 * fuzz2);
    if (accept)
    {
        if (*radius < 0.0f)
            *radius = -*radius;
    }
    return accept;
}

static int d2d_arc_get_piece_count(const D2D_POINT_2F *start, const D2D_POINT_2F *end,
        bool large_arc, bool sweep_up, float *cos_angle, float *sin_angle)
{
    float angle;
    int count;

    *cos_angle = d2d_point_dot(start, end);
    *sin_angle = start->x * end->y - start->y * end->x;

    if (*cos_angle >= 0.0f)
    {
        if (!large_arc) return 1;
        count = 4;
    }
    else
    {
        count = large_arc ? 3 : 2;
    }

    angle = atan2f(*sin_angle, *cos_angle);
    if (sweep_up)
    {
        if (angle < 0.0f)
            angle += 2.0f * M_PI;
    }
    else
    {
        if (angle > 0.0f)
            angle -= 2.0f * M_PI;
    }

    angle /= count;
    *cos_angle = cosf(angle);
    *sin_angle = sinf(angle);

    return count;
}

static float d2d_arc_get_bezier_distance(float rDot, bool sweep_up)
{
    float denom_squared, denominator;
    const float fuzz = 1.e-6;
    float numerator, rA, dist;

    rA = 0.5f * (1.0f + rDot);
    if (rA < 0.0f)
        return 0.0f;

    denom_squared = 1.0f - rA;
    if (denom_squared <= 0.0f)
        return 0.0f;

    denominator = sqrt(denom_squared);
    numerator = (4.0f / 3.0f) * (1.0f - sqrt(rA));

    dist = (numerator <= denominator * fuzz) ? 0.0f : numerator / denominator;
    if (!sweep_up)
        dist = -dist;

    return dist;
}

/* Approximation logic is taken in its entirety from WpfGfx graphics core of
   Windows Presentation Foundation framework, distributed under MIT license. */
static int d2d_arc_to_bezier(const D2D_POINT_2F *start_point, const D2D1_ARC_SEGMENT *arc,
        D2D_POINT_2F *points)
{
    float x, y, rHalfChord2, rCos, rSin, rCosArcAngle, rSinArcAngle, dist, rotation;
    D2D_POINT_2F ptStart, ptEnd, vecToBez1, vecToBez2;
    const float FUZZ = 1.e-6;
    const float PI_OVER_180 = 0.0174532925199432957692;
    bool large_arc, sweep_up, zero_center = false;
    D2D_POINT_2F center, radius;
    D2D1_MATRIX_3X2_F m;
    int cPieces = -1;

    float fuzz2 = FUZZ * FUZZ;
    int i, j;

    d2d_point_set(&radius, arc->size.width, arc->size.height);
    rotation = arc->rotationAngle;
    large_arc = arc->arcSize == D2D1_ARC_SIZE_LARGE;
    sweep_up = arc->sweepDirection == D2D1_SWEEP_DIRECTION_CLOCKWISE;

    x = 0.5f * (arc->point.x - start_point->x);
    y = 0.5f * (arc->point.y - start_point->y);

    rHalfChord2 = x * x + y * y;
    if (rHalfChord2 < fuzz2)
        return -1;

    if (!d2d_arc_check_radius(rHalfChord2, fuzz2, &radius.x) ||
        !d2d_arc_check_radius(rHalfChord2, fuzz2, &radius.y))
    {
        points[0] = arc->point;
        return 0;
    }

    if (fabs(rotation) < FUZZ)
    {
        rCos = 1.0f;
        rSin = 0.0f;
    }
    else
    {
        float tmp;

        rotation = -rotation * PI_OVER_180;

        rCos = cosf(rotation);
        rSin = sinf(rotation);

        tmp = x * rCos - y * rSin;
        y = x * rSin + y * rCos;
        x = tmp;
    }

    x /= radius.x;
    y /= radius.y;

    rHalfChord2 = x * x + y * y;
    if (rHalfChord2 > 1.0f)
    {
        float tmp = sqrtf(rHalfChord2);

        radius.x *= tmp;
        radius.y *= tmp;
        center.x = center.y = 0.0f;
        zero_center = true;

        x /= tmp;
        y /= tmp;
    }
    else
    {
        float tmp = sqrtf((1.0f - rHalfChord2) / rHalfChord2);
        if (large_arc != sweep_up)
        {
            center.x = -tmp * y;
            center.y = tmp * x;
        }
        else
        {
            center.x = tmp * y;
            center.y = -tmp * x;
        }
    }

    d2d_point_set(&ptStart, -x - center.x, -y - center.y);
    d2d_point_set(&ptEnd, x - center.x, y - center.y);

    m._11 = rCos * radius.x;
    m._12 = -rSin * radius.x;
    m._21 = rSin * radius.y;
    m._22 = rCos * radius.y;
    m._31 = 0.5f * (arc->point.x + start_point->x);
    m._32 = 0.5f * (arc->point.y + start_point->y);
    if (!zero_center)
    {
        m._31 += (m._11 * center.x + m._21 * center.y);
        m._32 += (m._12 * center.x + m._22 * center.y);
    }

    cPieces = d2d_arc_get_piece_count(&ptStart, &ptEnd, large_arc, sweep_up, &rCosArcAngle, &rSinArcAngle);

    dist = d2d_arc_get_bezier_distance(rCosArcAngle, sweep_up);
    d2d_point_set(&vecToBez1, -dist * ptStart.y, dist * ptStart.x);

    j = 0;
    for (i = 1; i < cPieces; ++i)
    {
        D2D_POINT_2F ptPieceEnd;

        d2d_point_set(&ptPieceEnd, ptStart.x * rCosArcAngle - ptStart.y * rSinArcAngle,
                              ptStart.x * rSinArcAngle + ptStart.y * rCosArcAngle);
        d2d_point_set(&vecToBez2, -dist * ptPieceEnd.y, dist * ptPieceEnd.x);

        d2d_point_transform(&points[j++], &m, ptStart.x + vecToBez1.x, ptStart.y + vecToBez1.y);
        d2d_point_transform(&points[j++], &m, ptPieceEnd.x - vecToBez2.x, ptPieceEnd.y - vecToBez2.y);
        d2d_point_transform(&points[j++], &m, ptPieceEnd.x, ptPieceEnd.y);

        ptStart = ptPieceEnd;
        vecToBez1 = vecToBez2;
    }

    d2d_point_set(&vecToBez2, -dist * ptEnd.y, dist * ptEnd.x);
    d2d_point_transform(&points[j++], &m, ptStart.x + vecToBez1.x, ptStart.y + vecToBez1.y);
    d2d_point_transform(&points[j++], &m, ptEnd.x - vecToBez2.x, ptEnd.y - vecToBez2.y);
    d2d_point_set(&points[j], arc->point.x, arc->point.y);

    return cPieces;
}

static bool d2d_figure_add_arc(struct d2d_figure *figure, const D2D1_ARC_SEGMENT *arc)
{
    size_t last = figure->vertex_count - 1;
    D2D_POINT_2F points[12];
    int count = 0;

    count = d2d_arc_to_bezier(&figure->vertices[last], arc, points);

    if (count > 0)
    {
        return d2d_figure_add_beziers(figure, (D2D1_BEZIER_SEGMENT *)points, count);
    }
    else if (count == 0)
    {
        return d2d_figure_add_lines(figure, points, 1);
    }

    return true;
}

static bool d2d_figure_produce_vertices(struct d2d_figure *figure)
{
    union
    {
        const struct d2d_segment *segment;
        const struct d2d_segment_beziers *beziers;
        const struct d2d_segment_quadratic_beziers *quad_beziers;
        const struct d2d_segment_lines *lines;
        const struct d2d_segment_arcs *arcs;
    } s = { (struct d2d_segment *)figure->segments.data };
    unsigned int i, j;
    size_t size = 0;

    for (i = 0; i < figure->segments.count; ++i)
    {
        switch (s.segment->type)
        {
            case D2D_SEGMENT_TYPE_BEZIERS:
                if (!d2d_figure_add_beziers(figure, s.beziers->segments, s.beziers->count))
                    return false;

                size = FIELD_OFFSET(struct d2d_segment_beziers, segments[s.beziers->count]);
                break;
            case D2D_SEGMENT_TYPE_QUADRATIC_BEZIERS:
                if (!d2d_figure_add_quadratic_beziers(figure, s.quad_beziers->segments, s.quad_beziers->count))
                    return false;

                size = FIELD_OFFSET(struct d2d_segment_quadratic_beziers, segments[s.quad_beziers->count]);
                break;
            case D2D_SEGMENT_TYPE_LINES:
                if (!d2d_figure_add_lines(figure, s.lines->points, s.lines->count))
                    return false;

                size = FIELD_OFFSET(struct d2d_segment_lines, points[s.lines->count]);
                break;
            case D2D_SEGMENT_TYPE_ARCS:
                for (j = 0; j < s.arcs->count; ++j)
                {
                    if (!d2d_figure_add_arc(figure, &s.arcs->segments[j]))
                        return false;
                }

                size = FIELD_OFFSET(struct d2d_segment_arcs, segments[s.arcs->count]);
                break;
            default:
                ;
        }

        s.segment = (struct d2d_segment *)((uint8_t *)s.segment + size);
    }

    return true;
}

static bool d2d_figure_begin(struct d2d_figure *figure, D2D1_POINT_2F start_point,
        D2D1_FIGURE_BEGIN figure_begin)
{
    if (figure_begin == D2D1_FIGURE_BEGIN_HOLLOW)
        figure->flags |= D2D_FIGURE_FLAG_HOLLOW;

    return d2d_figure_add_vertex(figure, start_point);
}

static bool d2d_figure_end(struct d2d_figure *figure, D2D1_FIGURE_END figure_end)
{
    /* Propagate allocation failures from deferred segment replay instead of
     * dereferencing a partially-materialized vertex array below. */
    if (!d2d_figure_produce_vertices(figure))
        return false;

    if (memcmp(&figure->vertices[0], &figure->vertices[figure->vertex_count - 1], sizeof(*figure->vertices)))
        figure->vertex_types[figure->vertex_count - 1] = D2D_VERTEX_TYPE_LINE;
    else
        figure->vertex_types[figure->vertex_count - 1] = D2D_VERTEX_TYPE_END;
    if (figure_end == D2D1_FIGURE_END_CLOSED)
        figure->flags |= D2D_FIGURE_FLAG_CLOSED;

    return true;
}

static void d2d_figure_cleanup(struct d2d_figure *figure)
{
    free(figure->original_bezier_controls);
    free(figure->bezier_controls);
    free(figure->vertices);
    free(figure->vertex_types);
    free(figure->segments.data);
    memset(figure, 0, sizeof(*figure));
}

static void d2d_cdt_edge_rot(struct d2d_cdt_edge_ref *dst, const struct d2d_cdt_edge_ref *src)
{
    dst->idx = src->idx;
    dst->r = (src->r + D2D_EDGE_NEXT_ROT) & 3;
}

static void d2d_cdt_edge_sym(struct d2d_cdt_edge_ref *dst, const struct d2d_cdt_edge_ref *src)
{
    dst->idx = src->idx;
    dst->r = (src->r + D2D_EDGE_NEXT_SYM) & 3;
}

static void d2d_cdt_edge_tor(struct d2d_cdt_edge_ref *dst, const struct d2d_cdt_edge_ref *src)
{
    dst->idx = src->idx;
    dst->r = (src->r + D2D_EDGE_NEXT_TOR) & 3;
}

static void d2d_cdt_edge_next_left(const struct d2d_cdt *cdt,
        struct d2d_cdt_edge_ref *dst, const struct d2d_cdt_edge_ref *src)
{
    d2d_cdt_edge_rot(dst, &cdt->edges[src->idx].next[(src->r + D2D_EDGE_NEXT_TOR) & 3]);
}

static void d2d_cdt_edge_next_origin(const struct d2d_cdt *cdt,
        struct d2d_cdt_edge_ref *dst, const struct d2d_cdt_edge_ref *src)
{
    *dst = cdt->edges[src->idx].next[src->r];
}

static void d2d_cdt_edge_prev_origin(const struct d2d_cdt *cdt,
        struct d2d_cdt_edge_ref *dst, const struct d2d_cdt_edge_ref *src)
{
    d2d_cdt_edge_rot(dst, &cdt->edges[src->idx].next[(src->r + D2D_EDGE_NEXT_ROT) & 3]);
}

static size_t d2d_cdt_edge_origin(const struct d2d_cdt *cdt, const struct d2d_cdt_edge_ref *e)
{
    return cdt->edges[e->idx].vertex[e->r >> 1];
}

static size_t d2d_cdt_edge_destination(const struct d2d_cdt *cdt, const struct d2d_cdt_edge_ref *e)
{
    return cdt->edges[e->idx].vertex[!(e->r >> 1)];
}

/* Keep the table of starting edges at the edge with the lowest index. */
static void d2d_cdt_vertex_edge_update(const struct d2d_cdt *cdt, size_t idx, size_t vertex)
{
    struct d2d_cdt_edge_ref *cached, e;

    if (!cdt->vertex_edge || vertex >= cdt->vertex_count)
        return;

    e.idx = idx;
    e.r = cdt->edges[idx].vertex[0] == vertex ? 0 : 2;
    cached = &cdt->vertex_edge[vertex];
    if (cached->idx >= cdt->edge_count || (cdt->edges[cached->idx].flags & D2D_CDT_EDGE_FLAG_FREED)
            || d2d_cdt_edge_origin(cdt, cached) != vertex
            || e.idx < cached->idx || (e.idx == cached->idx && e.r < cached->r))
        *cached = e;
}

static void d2d_cdt_edge_set_origin(const struct d2d_cdt *cdt,
        const struct d2d_cdt_edge_ref *e, size_t vertex)
{
    cdt->edges[e->idx].vertex[e->r >> 1] = vertex;
    d2d_cdt_vertex_edge_update(cdt, e->idx, vertex);
}

static void d2d_cdt_edge_set_destination(const struct d2d_cdt *cdt,
        const struct d2d_cdt_edge_ref *e, size_t vertex)
{
    cdt->edges[e->idx].vertex[!(e->r >> 1)] = vertex;
    d2d_cdt_vertex_edge_update(cdt, e->idx, vertex);
}

static float d2d_cdt_ccw(const struct d2d_cdt *cdt, size_t a, size_t b, size_t c)
{
    return d2d_point_ccw(&cdt->vertices[a], &cdt->vertices[b], &cdt->vertices[c]);
}

static BOOL d2d_cdt_rightof(const struct d2d_cdt *cdt, size_t p, const struct d2d_cdt_edge_ref *e)
{
    return d2d_cdt_ccw(cdt, p, d2d_cdt_edge_destination(cdt, e), d2d_cdt_edge_origin(cdt, e)) > 0.0f;
}

static BOOL d2d_cdt_leftof(const struct d2d_cdt *cdt, size_t p, const struct d2d_cdt_edge_ref *e)
{
    return d2d_cdt_ccw(cdt, p, d2d_cdt_edge_origin(cdt, e), d2d_cdt_edge_destination(cdt, e)) > 0.0f;
}

/* |ax ay|
 * |bx by| */
static void d2d_fp_four_det2x2(float *out, float ax, float ay, float bx, float by)
{
    float axby[2], aybx[2];

    d2d_fp_two_product(axby, ax, by);
    d2d_fp_two_product(aybx, ay, bx);
    d2d_fp_two_two_diff(out, axby, aybx);
}

/* (a->x² + a->y²) * det2x2 */
static void d2d_fp_sub_det3x3(float *out, size_t *out_len, const struct d2d_fp_two_vec2 *a, const float *det2x2)
{
    size_t axd_len, ayd_len, axxd_len, ayyd_len;
    float axd[8], ayd[8], axxd[16], ayyd[16];

    d2d_fp_scale_expansion_zeroelim(axd, &axd_len, det2x2, 4, a->x[1]);
    d2d_fp_scale_expansion_zeroelim(axxd, &axxd_len, axd, axd_len, a->x[1]);
    d2d_fp_scale_expansion_zeroelim(ayd, &ayd_len, det2x2, 4, a->y[1]);
    d2d_fp_scale_expansion_zeroelim(ayyd, &ayyd_len, ayd, ayd_len, a->y[1]);
    d2d_fp_fast_expansion_sum_zeroelim(out, out_len, axxd, axxd_len, ayyd, ayyd_len);
}

/* det_abt = det_ab * c[0]
 * fin += c[0] * (az * b - bz * a + c[1] * det_ab * 2.0f) */
static void d2d_cdt_incircle_refine1(struct d2d_fp_fin *fin, float *det_abt, size_t *det_abt_len,
        const float *det_ab, float a, const float *az, float b, const float *bz, const float *c)
{
    size_t temp48_len, temp32_len, temp16a_len, temp16b_len, temp16c_len, temp8_len;
    float temp48[48], temp32[32], temp16a[16], temp16b[16], temp16c[16], temp8[8];
    float *swap;

    d2d_fp_scale_expansion_zeroelim(det_abt, det_abt_len, det_ab, 4, c[0]);
    d2d_fp_scale_expansion_zeroelim(temp16a, &temp16a_len, det_abt, *det_abt_len, 2.0f * c[1]);
    d2d_fp_scale_expansion_zeroelim(temp8, &temp8_len, az, 4, c[0]);
    d2d_fp_scale_expansion_zeroelim(temp16b, &temp16b_len, temp8, temp8_len, b);
    d2d_fp_scale_expansion_zeroelim(temp8, &temp8_len, bz, 4, c[0]);
    d2d_fp_scale_expansion_zeroelim(temp16c, &temp16c_len, temp8, temp8_len, -a);
    d2d_fp_fast_expansion_sum_zeroelim(temp32, &temp32_len, temp16a, temp16a_len, temp16b, temp16b_len);
    d2d_fp_fast_expansion_sum_zeroelim(temp48, &temp48_len, temp16c, temp16c_len, temp32, temp32_len);
    d2d_fp_fast_expansion_sum_zeroelim(fin->other, &fin->length, fin->now, fin->length, temp48, temp48_len);
    swap = fin->now; fin->now = fin->other; fin->other = swap;
}

static void d2d_cdt_incircle_refine2(struct d2d_fp_fin *fin, const struct d2d_fp_two_vec2 *a,
        const struct d2d_fp_two_vec2 *b, const float *bz, const struct d2d_fp_two_vec2 *c, const float *cz,
        const float *axt_det_bc, size_t axt_det_bc_len, const float *ayt_det_bc, size_t ayt_det_bc_len)
{
    size_t temp64_len, temp48_len, temp32a_len, temp32b_len, temp16a_len, temp16b_len, temp8_len;
    float temp64[64], temp48[48], temp32a[32], temp32b[32], temp16a[16], temp16b[16], temp8[8];
    float bct[8], bctt[4], temp4a[4], temp4b[4], temp2a[2], temp2b[2];
    size_t bct_len, bctt_len;
    float *swap;

    /* bct = (b->x[0] * c->y[1] + b->x[1] * c->y[0]) - (c->x[0] * b->y[1] + c->x[1] * b->y[0]) */
    /* bctt = b->x[0] * c->y[0] + c->x[0] * b->y[0] */
    if (b->x[0] != 0.0f || b->y[0] != 0.0f || c->x[0] != 0.0f || c->y[0] != 0.0f)
    {
        d2d_fp_two_product(temp2a, b->x[0], c->y[1]);
        d2d_fp_two_product(temp2b, b->x[1], c->y[0]);
        d2d_fp_two_two_sum(temp4a, temp2a, temp2b);
        d2d_fp_two_product(temp2a, c->x[0], -b->y[1]);
        d2d_fp_two_product(temp2b, c->x[1], -b->y[0]);
        d2d_fp_two_two_sum(temp4b, temp2a, temp2b);
        d2d_fp_fast_expansion_sum_zeroelim(bct, &bct_len, temp4a, 4, temp4b, 4);

        d2d_fp_two_product(temp2a, b->x[0], c->y[0]);
        d2d_fp_two_product(temp2b, c->x[0], b->y[0]);
        d2d_fp_two_two_diff(bctt, temp2a, temp2b);
        bctt_len = 4;
    }
    else
    {
        bct[0] = 0.0f;
        bct_len = 1;
        bctt[0] = 0.0f;
        bctt_len = 1;
    }

    if (a->x[0] != 0.0f)
    {
        size_t axt_bct_len, axt_bctt_len;
        float axt_bct[16], axt_bctt[8];

        /* fin += a->x[0] * (axt_det_bc + bct * 2.0f * a->x[1]) */
        d2d_fp_scale_expansion_zeroelim(temp16a, &temp16a_len, axt_det_bc, axt_det_bc_len, a->x[0]);
        d2d_fp_scale_expansion_zeroelim(axt_bct, &axt_bct_len, bct, bct_len, a->x[0]);
        d2d_fp_scale_expansion_zeroelim(temp32a, &temp32a_len, axt_bct, axt_bct_len, 2.0f * a->x[1]);
        d2d_fp_fast_expansion_sum_zeroelim(temp48, &temp48_len, temp16a, temp16a_len, temp32a, temp32a_len);
        d2d_fp_fast_expansion_sum_zeroelim(fin->other, &fin->length, fin->now, fin->length, temp48, temp48_len);
        swap = fin->now; fin->now = fin->other; fin->other = swap;

        if (b->y[0] != 0.0f)
        {
            /* fin += a->x[0] * cz * b->y[0] */
            d2d_fp_scale_expansion_zeroelim(temp8, &temp8_len, cz, 4, a->x[0]);
            d2d_fp_scale_expansion_zeroelim(temp16a, &temp16a_len, temp8, temp8_len, b->y[0]);
            d2d_fp_fast_expansion_sum_zeroelim(fin->other, &fin->length, fin->now, fin->length, temp16a, temp16a_len);
            swap = fin->now; fin->now = fin->other; fin->other = swap;
        }

        if (c->y[0] != 0.0f)
        {
            /* fin -= a->x[0] * bz * c->y[0] */
            d2d_fp_scale_expansion_zeroelim(temp8, &temp8_len, bz, 4, -a->x[0]);
            d2d_fp_scale_expansion_zeroelim(temp16a, &temp16a_len, temp8, temp8_len, c->y[0]);
            d2d_fp_fast_expansion_sum_zeroelim(fin->other, &fin->length, fin->now, fin->length, temp16a, temp16a_len);
            swap = fin->now; fin->now = fin->other; fin->other = swap;
        }

        /* fin += a->x[0] * (bct * a->x[0] + bctt * (2.0f * a->x[1] + a->x[0])) */
        d2d_fp_scale_expansion_zeroelim(temp32a, &temp32a_len, axt_bct, axt_bct_len, a->x[0]);
        d2d_fp_scale_expansion_zeroelim(axt_bctt, &axt_bctt_len, bctt, bctt_len, a->x[0]);
        d2d_fp_scale_expansion_zeroelim(temp16a, &temp16a_len, axt_bctt, axt_bctt_len, 2.0f * a->x[1]);
        d2d_fp_scale_expansion_zeroelim(temp16b, &temp16b_len, axt_bctt, axt_bctt_len, a->x[0]);
        d2d_fp_fast_expansion_sum_zeroelim(temp32b, &temp32b_len, temp16a, temp16a_len, temp16b, temp16b_len);
        d2d_fp_fast_expansion_sum_zeroelim(temp64, &temp64_len, temp32a, temp32a_len, temp32b, temp32b_len);
        d2d_fp_fast_expansion_sum_zeroelim(fin->other, &fin->length, fin->now, fin->length, temp64, temp64_len);
        swap = fin->now; fin->now = fin->other; fin->other = swap;
    }

    if (a->y[0] != 0.0f)
    {
        size_t ayt_bct_len, ayt_bctt_len;
        float ayt_bct[16], ayt_bctt[8];

        /* fin += a->y[0] * (ayt_det_bc + bct * 2.0f * a->y[1]) */
        d2d_fp_scale_expansion_zeroelim(temp16a, &temp16a_len, ayt_det_bc, ayt_det_bc_len, a->y[0]);
        d2d_fp_scale_expansion_zeroelim(ayt_bct, &ayt_bct_len, bct, bct_len, a->y[0]);
        d2d_fp_scale_expansion_zeroelim(temp32a, &temp32a_len, ayt_bct, ayt_bct_len, 2.0f * a->y[1]);
        d2d_fp_fast_expansion_sum_zeroelim(temp48, &temp48_len, temp16a, temp16a_len, temp32a, temp32a_len);
        d2d_fp_fast_expansion_sum_zeroelim(fin->other, &fin->length, fin->now, fin->length, temp48, temp48_len);
        swap = fin->now; fin->now = fin->other; fin->other = swap;

        /* fin += a->y[0] * (bct * a->y[0] + bctt * (2.0f * a->y[1] + a->y[0])) */
        d2d_fp_scale_expansion_zeroelim(temp32a, &temp32a_len, ayt_bct, ayt_bct_len, a->y[0]);
        d2d_fp_scale_expansion_zeroelim(ayt_bctt, &ayt_bctt_len, bctt, bctt_len, a->y[0]);
        d2d_fp_scale_expansion_zeroelim(temp16a, &temp16a_len, ayt_bctt, ayt_bctt_len, 2.0f * a->y[1]);
        d2d_fp_scale_expansion_zeroelim(temp16b, &temp16b_len, ayt_bctt, ayt_bctt_len, a->y[0]);
        d2d_fp_fast_expansion_sum_zeroelim(temp32b, &temp32b_len, temp16a, temp16a_len, temp16b, temp16b_len);
        d2d_fp_fast_expansion_sum_zeroelim(temp64, &temp64_len, temp32a, temp32a_len, temp32b, temp32b_len);
        d2d_fp_fast_expansion_sum_zeroelim(fin->other, &fin->length, fin->now, fin->length, temp64, temp64_len);
        swap = fin->now; fin->now = fin->other; fin->other = swap;
    }
}

/* Determine if point D is inside or outside the circle defined by points A,
 * B, C. As explained in the paper by Guibas and Stolfi, this is equivalent to
 * calculating the signed volume of the tetrahedron defined by projecting the
 * points onto the paraboloid of revolution x = x² + y²,
 * λ:(x, y) → (x, y, x² + y²). I.e., D is inside the cirlce if
 *
 * |λ(A) 1|
 * |λ(B) 1| > 0
 * |λ(C) 1|
 * |λ(D) 1|
 *
 * After translating D to the origin, that becomes:
 *
 * |λ(A-D)|
 * |λ(B-D)| > 0
 * |λ(C-D)|
 *
 * This implementation is based on the paper "Adaptive Precision
 * Floating-Point Arithmetic and Fast Robust Geometric Predicates" and
 * associated (Public Domain) code by Jonathan Richard Shewchuk. */
static BOOL d2d_cdt_incircle(const struct d2d_cdt *cdt, size_t a, size_t b, size_t c, size_t d)
{
    static const float err_bound_result = (3.0f + 8.0f * D2D_FP_EPS) * D2D_FP_EPS;
    static const float err_bound_a = (10.0f + 96.0f * D2D_FP_EPS) * D2D_FP_EPS;
    static const float err_bound_b = (4.0f + 48.0f * D2D_FP_EPS) * D2D_FP_EPS;
    static const float err_bound_c = (44.0f + 576.0f * D2D_FP_EPS) * D2D_FP_EPS * D2D_FP_EPS;

    size_t axt_det_bc_len, ayt_det_bc_len, bxt_det_ca_len, byt_det_ca_len, cxt_det_ab_len, cyt_det_ab_len;
    float axt_det_bc[8], ayt_det_bc[8], bxt_det_ca[8], byt_det_ca[8], cxt_det_ab[8], cyt_det_ab[8];
    float fin1[1152], fin2[1152], temp64[64], sub_det_a[32], sub_det_b[32], sub_det_c[32];
    float det_bc[4], det_ca[4], det_ab[4], daz[4], dbz[4], dcz[4], temp2a[2], temp2b[2];
    size_t temp64_len, sub_det_a_len, sub_det_b_len, sub_det_c_len;
    float dbxdcy, dbydcx, dcxday, dcydax, daxdby, daydbx;
    const D2D1_POINT_2F *p = cdt->vertices;
    struct d2d_fp_two_vec2 da, db, dc;
    float permanent, err_bound, det;
    struct d2d_fp_fin fin;

    da.x[1] = p[a].x - p[d].x;
    da.y[1] = p[a].y - p[d].y;
    db.x[1] = p[b].x - p[d].x;
    db.y[1] = p[b].y - p[d].y;
    dc.x[1] = p[c].x - p[d].x;
    dc.y[1] = p[c].y - p[d].y;

    daz[3] = da.x[1] * da.x[1] + da.y[1] * da.y[1];
    dbxdcy = db.x[1] * dc.y[1];
    dbydcx = db.y[1] * dc.x[1];

    dbz[3] = db.x[1] * db.x[1] + db.y[1] * db.y[1];
    dcxday = dc.x[1] * da.y[1];
    dcydax = dc.y[1] * da.x[1];

    dcz[3] = dc.x[1] * dc.x[1] + dc.y[1] * dc.y[1];
    daxdby = da.x[1] * db.y[1];
    daydbx = da.y[1] * db.x[1];

    det = daz[3] * (dbxdcy - dbydcx) + dbz[3] * (dcxday - dcydax) + dcz[3] * (daxdby - daydbx);
    permanent = daz[3] * (fabsf(dbxdcy) + fabsf(dbydcx))
            + dbz[3] * (fabsf(dcxday) + fabsf(dcydax))
            + dcz[3] * (fabsf(daxdby) + fabsf(daydbx));
    err_bound = err_bound_a * permanent;
    if (det > err_bound || -det > err_bound)
        return det > 0.0f;

    fin.now = fin1;
    fin.other = fin2;

    d2d_fp_four_det2x2(det_bc, db.x[1], db.y[1], dc.x[1], dc.y[1]);
    d2d_fp_sub_det3x3(sub_det_a, &sub_det_a_len, &da, det_bc);

    d2d_fp_four_det2x2(det_ca, dc.x[1], dc.y[1], da.x[1], da.y[1]);
    d2d_fp_sub_det3x3(sub_det_b, &sub_det_b_len, &db, det_ca);

    d2d_fp_four_det2x2(det_ab, da.x[1], da.y[1], db.x[1], db.y[1]);
    d2d_fp_sub_det3x3(sub_det_c, &sub_det_c_len, &dc, det_ab);

    d2d_fp_fast_expansion_sum_zeroelim(temp64, &temp64_len, sub_det_a, sub_det_a_len, sub_det_b, sub_det_b_len);
    d2d_fp_fast_expansion_sum_zeroelim(fin.now, &fin.length, temp64, temp64_len, sub_det_c, sub_det_c_len);
    det = d2d_fp_estimate(fin.now, fin.length);
    err_bound = err_bound_b * permanent;
    if (det >= err_bound || -det >= err_bound)
        return det > 0.0f;

    d2d_fp_two_diff_tail(&da.x[0], p[a].x, p[d].x, da.x[1]);
    d2d_fp_two_diff_tail(&da.y[0], p[a].y, p[d].y, da.y[1]);
    d2d_fp_two_diff_tail(&db.x[0], p[b].x, p[d].x, db.x[1]);
    d2d_fp_two_diff_tail(&db.y[0], p[b].y, p[d].y, db.y[1]);
    d2d_fp_two_diff_tail(&dc.x[0], p[c].x, p[d].x, dc.x[1]);
    d2d_fp_two_diff_tail(&dc.y[0], p[c].y, p[d].y, dc.y[1]);
    if (da.x[0] == 0.0f && db.x[0] == 0.0f && dc.x[0] == 0.0f
            && da.y[0] == 0.0f && db.y[0] == 0.0f && dc.y[0] == 0.0f)
        return det > 0.0f;

    err_bound = err_bound_c * permanent + err_bound_result * fabsf(det);
    det += (daz[3] * ((db.x[1] * dc.y[0] + dc.y[1] * db.x[0]) - (db.y[1] * dc.x[0] + dc.x[1] * db.y[0]))
            + 2.0f * (da.x[1] * da.x[0] + da.y[1] * da.y[0]) * (db.x[1] * dc.y[1] - db.y[1] * dc.x[1]))
            + (dbz[3] * ((dc.x[1] * da.y[0] + da.y[1] * dc.x[0]) - (dc.y[1] * da.x[0] + da.x[1] * dc.y[0]))
            + 2.0f * (db.x[1] * db.x[0] + db.y[1] * db.y[0]) * (dc.x[1] * da.y[1] - dc.y[1] * da.x[1]))
            + (dcz[3] * ((da.x[1] * db.y[0] + db.y[1] * da.x[0]) - (da.y[1] * db.x[0] + db.x[1] * da.y[0]))
            + 2.0f * (dc.x[1] * dc.x[0] + dc.y[1] * dc.y[0]) * (da.x[1] * db.y[1] - da.y[1] * db.x[1]));
    if (det >= err_bound || -det >= err_bound)
        return det > 0.0f;

    if (db.x[0] != 0.0f || db.y[0] != 0.0f || dc.x[0] != 0.0f || dc.y[0] != 0.0f)
    {
        d2d_fp_square(temp2a, da.x[1]);
        d2d_fp_square(temp2b, da.y[1]);
        d2d_fp_two_two_sum(daz, temp2a, temp2b);
    }
    if (dc.x[0] != 0.0f || dc.y[0] != 0.0f || da.x[0] != 0.0f || da.y[0] != 0.0f)
    {
        d2d_fp_square(temp2a, db.x[1]);
        d2d_fp_square(temp2b, db.y[1]);
        d2d_fp_two_two_sum(dbz, temp2a, temp2b);
    }
    if (da.x[0] != 0.0f || da.y[0] != 0.0f || db.x[0] != 0.0f || db.y[0] != 0.0f)
    {
        d2d_fp_square(temp2a, dc.x[1]);
        d2d_fp_square(temp2b, dc.y[1]);
        d2d_fp_two_two_sum(dcz, temp2a, temp2b);
    }

    if (da.x[0] != 0.0f)
        d2d_cdt_incircle_refine1(&fin, axt_det_bc, &axt_det_bc_len, det_bc, dc.y[1], dcz, db.y[1], dbz, da.x);
    if (da.y[0] != 0.0f)
        d2d_cdt_incircle_refine1(&fin, ayt_det_bc, &ayt_det_bc_len, det_bc, db.x[1], dbz, dc.x[1], dcz, da.y);
    if (db.x[0] != 0.0f)
        d2d_cdt_incircle_refine1(&fin, bxt_det_ca, &bxt_det_ca_len, det_ca, da.y[1], daz, dc.y[1], dcz, db.x);
    if (db.y[0] != 0.0f)
        d2d_cdt_incircle_refine1(&fin, byt_det_ca, &byt_det_ca_len, det_ca, dc.x[1], dcz, da.x[1], daz, db.y);
    if (dc.x[0] != 0.0f)
        d2d_cdt_incircle_refine1(&fin, cxt_det_ab, &cxt_det_ab_len, det_ab, db.y[1], dbz, da.y[1], daz, dc.x);
    if (dc.y[0] != 0.0f)
        d2d_cdt_incircle_refine1(&fin, cyt_det_ab, &cyt_det_ab_len, det_ab, da.x[1], daz, db.x[1], dbz, dc.y);

    if (da.x[0] != 0.0f || da.y[0] != 0.0f)
        d2d_cdt_incircle_refine2(&fin, &da, &db, dbz, &dc, dcz,
                axt_det_bc, axt_det_bc_len, ayt_det_bc, ayt_det_bc_len);
    if (db.x[0] != 0.0f || db.y[0] != 0.0f)
        d2d_cdt_incircle_refine2(&fin, &db, &dc, dcz, &da, daz,
                bxt_det_ca, bxt_det_ca_len, byt_det_ca, byt_det_ca_len);
    if (dc.x[0] != 0.0f || dc.y[0] != 0.0f)
        d2d_cdt_incircle_refine2(&fin, &dc, &da, daz, &db, dbz,
                cxt_det_ab, cxt_det_ab_len, cyt_det_ab, cyt_det_ab_len);

    return fin.now[fin.length - 1] > 0.0f;
}

static void d2d_cdt_splice(const struct d2d_cdt *cdt, const struct d2d_cdt_edge_ref *a,
        const struct d2d_cdt_edge_ref *b)
{
    struct d2d_cdt_edge_ref ta, tb, alpha, beta;

    ta = cdt->edges[a->idx].next[a->r];
    tb = cdt->edges[b->idx].next[b->r];
    cdt->edges[a->idx].next[a->r] = tb;
    cdt->edges[b->idx].next[b->r] = ta;

    d2d_cdt_edge_rot(&alpha, &ta);
    d2d_cdt_edge_rot(&beta, &tb);

    ta = cdt->edges[alpha.idx].next[alpha.r];
    tb = cdt->edges[beta.idx].next[beta.r];
    cdt->edges[alpha.idx].next[alpha.r] = tb;
    cdt->edges[beta.idx].next[beta.r] = ta;
}

static BOOL d2d_cdt_create_edge(struct d2d_cdt *cdt, struct d2d_cdt_edge_ref *e)
{
    struct d2d_cdt_edge *edge;

    if (cdt->free_edge != ~0u)
    {
        e->idx = cdt->free_edge;
        cdt->free_edge = cdt->edges[e->idx].next[D2D_EDGE_NEXT_ORIGIN].idx;
    }
    else
    {
        if (!d2d_array_reserve((void **)&cdt->edges, &cdt->edges_size, cdt->edge_count + 1, sizeof(*cdt->edges)))
        {
            ERR("Failed to grow edges array.\n");
            return FALSE;
        }
        e->idx = cdt->edge_count++;
    }
    e->r = 0;

    edge = &cdt->edges[e->idx];
    edge->next[D2D_EDGE_NEXT_ORIGIN] = *e;
    d2d_cdt_edge_tor(&edge->next[D2D_EDGE_NEXT_ROT], e);
    d2d_cdt_edge_sym(&edge->next[D2D_EDGE_NEXT_SYM], e);
    d2d_cdt_edge_rot(&edge->next[D2D_EDGE_NEXT_TOR], e);
    edge->flags = 0;

    return TRUE;
}

static void d2d_cdt_destroy_edge(struct d2d_cdt *cdt, const struct d2d_cdt_edge_ref *e)
{
    struct d2d_cdt_edge_ref next, sym, prev;

    d2d_cdt_edge_next_origin(cdt, &next, e);
    if (next.idx != e->idx || next.r != e->r)
    {
        d2d_cdt_edge_prev_origin(cdt, &prev, e);
        d2d_cdt_splice(cdt, e, &prev);
    }

    d2d_cdt_edge_sym(&sym, e);

    d2d_cdt_edge_next_origin(cdt, &next, &sym);
    if (next.idx != sym.idx || next.r != sym.r)
    {
        d2d_cdt_edge_prev_origin(cdt, &prev, &sym);
        d2d_cdt_splice(cdt, &sym, &prev);
    }

    cdt->edges[e->idx].flags |= D2D_CDT_EDGE_FLAG_FREED;
    if (cdt->vertex_edge)
    {
        size_t v = cdt->edges[e->idx].vertex[0];

        if (v < cdt->vertex_count && cdt->vertex_edge[v].idx == e->idx)
            cdt->vertex_edge[v].idx = ~(size_t)0;
        v = cdt->edges[e->idx].vertex[1];
        if (v < cdt->vertex_count && cdt->vertex_edge[v].idx == e->idx)
            cdt->vertex_edge[v].idx = ~(size_t)0;
    }
    cdt->edges[e->idx].next[D2D_EDGE_NEXT_ORIGIN].idx = cdt->free_edge;
    cdt->free_edge = e->idx;
}

static BOOL d2d_cdt_connect(struct d2d_cdt *cdt, struct d2d_cdt_edge_ref *e,
        const struct d2d_cdt_edge_ref *a, const struct d2d_cdt_edge_ref *b)
{
    struct d2d_cdt_edge_ref tmp;

    if (!d2d_cdt_create_edge(cdt, e))
        return FALSE;
    d2d_cdt_edge_set_origin(cdt, e, d2d_cdt_edge_destination(cdt, a));
    d2d_cdt_edge_set_destination(cdt, e, d2d_cdt_edge_origin(cdt, b));
    d2d_cdt_edge_next_left(cdt, &tmp, a);
    d2d_cdt_splice(cdt, e, &tmp);
    d2d_cdt_edge_sym(&tmp, e);
    d2d_cdt_splice(cdt, &tmp, b);

    return TRUE;
}

static BOOL d2d_cdt_merge(struct d2d_cdt *cdt, struct d2d_cdt_edge_ref *left_outer,
        struct d2d_cdt_edge_ref *left_inner, struct d2d_cdt_edge_ref *right_inner,
        struct d2d_cdt_edge_ref *right_outer)
{
    struct d2d_cdt_edge_ref base_edge, tmp;

    /* Create the base edge between both parts. */
    for (;;)
    {
        if (d2d_cdt_leftof(cdt, d2d_cdt_edge_origin(cdt, right_inner), left_inner))
        {
            d2d_cdt_edge_next_left(cdt, left_inner, left_inner);
        }
        else if (d2d_cdt_rightof(cdt, d2d_cdt_edge_origin(cdt, left_inner), right_inner))
        {
            d2d_cdt_edge_sym(&tmp, right_inner);
            d2d_cdt_edge_next_origin(cdt, right_inner, &tmp);
        }
        else
        {
            break;
        }
    }

    d2d_cdt_edge_sym(&tmp, right_inner);
    if (!d2d_cdt_connect(cdt, &base_edge, &tmp, left_inner))
        return FALSE;
    if (d2d_cdt_edge_origin(cdt, left_inner) == d2d_cdt_edge_origin(cdt, left_outer))
        d2d_cdt_edge_sym(left_outer, &base_edge);
    if (d2d_cdt_edge_origin(cdt, right_inner) == d2d_cdt_edge_origin(cdt, right_outer))
        *right_outer = base_edge;

    for (;;)
    {
        struct d2d_cdt_edge_ref left_candidate, right_candidate, sym_base_edge;
        BOOL left_valid, right_valid;

        /* Find the left candidate. */
        d2d_cdt_edge_sym(&sym_base_edge, &base_edge);
        d2d_cdt_edge_next_origin(cdt, &left_candidate, &sym_base_edge);
        if ((left_valid = d2d_cdt_leftof(cdt, d2d_cdt_edge_destination(cdt, &left_candidate), &sym_base_edge)))
        {
            d2d_cdt_edge_next_origin(cdt, &tmp, &left_candidate);
            while (d2d_cdt_edge_destination(cdt, &tmp) != d2d_cdt_edge_destination(cdt, &sym_base_edge)
                    && d2d_cdt_incircle(cdt,
                    d2d_cdt_edge_origin(cdt, &sym_base_edge), d2d_cdt_edge_destination(cdt, &sym_base_edge),
                    d2d_cdt_edge_destination(cdt, &left_candidate), d2d_cdt_edge_destination(cdt, &tmp)))
            {
                d2d_cdt_destroy_edge(cdt, &left_candidate);
                left_candidate = tmp;
                d2d_cdt_edge_next_origin(cdt, &tmp, &left_candidate);
            }
        }
        d2d_cdt_edge_sym(&left_candidate, &left_candidate);

        /* Find the right candidate. */
        d2d_cdt_edge_prev_origin(cdt, &right_candidate, &base_edge);
        if ((right_valid = d2d_cdt_rightof(cdt, d2d_cdt_edge_destination(cdt, &right_candidate), &base_edge)))
        {
            d2d_cdt_edge_prev_origin(cdt, &tmp, &right_candidate);
            while (d2d_cdt_edge_destination(cdt, &tmp) != d2d_cdt_edge_destination(cdt, &base_edge)
                    && d2d_cdt_incircle(cdt,
                    d2d_cdt_edge_origin(cdt, &sym_base_edge), d2d_cdt_edge_destination(cdt, &sym_base_edge),
                    d2d_cdt_edge_destination(cdt, &right_candidate), d2d_cdt_edge_destination(cdt, &tmp)))
            {
                d2d_cdt_destroy_edge(cdt, &right_candidate);
                right_candidate = tmp;
                d2d_cdt_edge_prev_origin(cdt, &tmp, &right_candidate);
            }
        }

        if (!left_valid && !right_valid)
            break;

        /* Connect the appropriate candidate with the base edge. */
        if (!left_valid || (right_valid && d2d_cdt_incircle(cdt,
                d2d_cdt_edge_origin(cdt, &left_candidate), d2d_cdt_edge_destination(cdt, &left_candidate),
                d2d_cdt_edge_origin(cdt, &right_candidate), d2d_cdt_edge_destination(cdt, &right_candidate))))
        {
            if (!d2d_cdt_connect(cdt, &base_edge, &right_candidate, &sym_base_edge))
                return FALSE;
        }
        else
        {
            if (!d2d_cdt_connect(cdt, &base_edge, &sym_base_edge, &left_candidate))
                return FALSE;
        }
    }

    return TRUE;
}

/* Create a Delaunay triangulation from a set of vertices. This is an
 * implementation of the divide-and-conquer algorithm described by Guibas and
 * Stolfi. Should be called with at least two vertices. */
static BOOL d2d_cdt_triangulate(struct d2d_cdt *cdt, size_t start_vertex, size_t vertex_count,
        struct d2d_cdt_edge_ref *left_edge, struct d2d_cdt_edge_ref *right_edge)
{
    struct d2d_cdt_edge_ref left_inner, left_outer, right_inner, right_outer, tmp;
    size_t cut;

    /* Only two vertices, create a single edge. */
    if (vertex_count == 2)
    {
        struct d2d_cdt_edge_ref a;

        if (!d2d_cdt_create_edge(cdt, &a))
            return FALSE;
        d2d_cdt_edge_set_origin(cdt, &a, start_vertex);
        d2d_cdt_edge_set_destination(cdt, &a, start_vertex + 1);

        *left_edge = a;
        d2d_cdt_edge_sym(right_edge, &a);

        return TRUE;
    }

    /* Three vertices, create a triangle. */
    if (vertex_count == 3)
    {
        struct d2d_cdt_edge_ref a, b, c;
        float det;

        if (!d2d_cdt_create_edge(cdt, &a))
            return FALSE;
        if (!d2d_cdt_create_edge(cdt, &b))
            return FALSE;
        d2d_cdt_edge_sym(&tmp, &a);
        d2d_cdt_splice(cdt, &tmp, &b);

        d2d_cdt_edge_set_origin(cdt, &a, start_vertex);
        d2d_cdt_edge_set_destination(cdt, &a, start_vertex + 1);
        d2d_cdt_edge_set_origin(cdt, &b, start_vertex + 1);
        d2d_cdt_edge_set_destination(cdt, &b, start_vertex + 2);

        det = d2d_cdt_ccw(cdt, start_vertex, start_vertex + 1, start_vertex + 2);
        if (det != 0.0f && !d2d_cdt_connect(cdt, &c, &b, &a))
            return FALSE;

        if (det < 0.0f)
        {
            d2d_cdt_edge_sym(left_edge, &c);
            *right_edge = c;
        }
        else
        {
            *left_edge = a;
            d2d_cdt_edge_sym(right_edge, &b);
        }

        return TRUE;
    }

    /* More than three vertices, divide. */
    cut = vertex_count / 2;
    if (!d2d_cdt_triangulate(cdt, start_vertex, cut, &left_outer, &left_inner))
        return FALSE;
    if (!d2d_cdt_triangulate(cdt, start_vertex + cut, vertex_count - cut, &right_inner, &right_outer))
        return FALSE;
    /* Merge the left and right parts. */
    if (!d2d_cdt_merge(cdt, &left_outer, &left_inner, &right_inner, &right_outer))
        return FALSE;

    *left_edge = left_outer;
    *right_edge = right_outer;
    return TRUE;
}

/* Order NaNs after all numbers and equal to each other, so that the result is
 * a total order.  Comparing the difference against zero instead would return
 * "less than" for every pair involving a NaN, including a pair of equal ones,
 * which is not an ordering qsort() and bsearch() can work with. */
static int d2d_compare_float(float a, float b)
{
    if (a < b)
        return -1;
    if (a > b)
        return 1;
    if (a == b)
        return 0;
    if (!isnan(a))
        return -1;
    if (!isnan(b))
        return 1;
    return 0;
}

static int __cdecl d2d_cdt_compare_vertices(const void *a, const void *b)
{
    const D2D1_POINT_2F *p0 = a;
    const D2D1_POINT_2F *p1 = b;
    int ret;

    if ((ret = d2d_compare_float(p0->x, p1->x)))
        return ret;

    return d2d_compare_float(p0->y, p1->y);
}

/* The crossings of a ray from the probe with the edges of one figure, added
 * to the score of d2d_path_geometry_point_inside(). A hollow figure is not
 * part of the filled area, and does not cut a hole into it either. */
static void d2d_figure_point_inside_score(const struct d2d_geometry *geometry, const struct d2d_figure *figure,
        const D2D1_POINT_2F *probe, BOOL triangles_only, unsigned int *score)
{
    const D2D1_POINT_2F *p0, *p1;
    D2D1_POINT_2F v_p, v_probe;
    size_t j, last;

    if (figure->flags & D2D_FIGURE_FLAG_HOLLOW)
        return;

    if (probe->x < figure->bounds.left || probe->x > figure->bounds.right
            || probe->y < figure->bounds.top || probe->y > figure->bounds.bottom)
        return;

    last = figure->vertex_count - 1;
    if (!triangles_only)
    {
        while (last && figure->vertex_types[last] == D2D_VERTEX_TYPE_NONE)
            --last;
    }
    p0 = &figure->vertices[last];
    for (j = 0; j <= last; ++j)
    {
        if (!triangles_only && figure->vertex_types[j] == D2D_VERTEX_TYPE_NONE)
            continue;

        p1 = &figure->vertices[j];
        d2d_point_subtract(&v_p, p1, p0);
        d2d_point_subtract(&v_probe, probe, p0);

        if ((probe->y < p0->y) != (probe->y < p1->y) && v_probe.x < v_p.x * (v_probe.y / v_p.y))
        {
            if (geometry->u.path.fill_mode == D2D1_FILL_MODE_ALTERNATE || (probe->y < p0->y))
                ++*score;
            else
                --*score;
        }

        p0 = p1;
    }
}

/* Determine whether a given point is inside the geometry, using the current
 * fill mode rule. */
static BOOL d2d_path_geometry_point_inside(const struct d2d_geometry *geometry,
        const D2D1_POINT_2F *probe, BOOL triangles_only)
{
    unsigned int score;
    size_t i;

    for (i = 0, score = 0; i < geometry->u.path.figure_count; ++i)
        d2d_figure_point_inside_score(geometry, &geometry->u.path.figures[i], probe, triangles_only, &score);

    return geometry->u.path.fill_mode == D2D1_FILL_MODE_ALTERNATE ? score & 1 : score;
}

/* The figures of a path sorted by the left side of their bounds, each with the
 * greatest right side among itself and the figures before it. A probe can only
 * lie within the bounds of a figure that starts at or left of it, and going
 * back from the last such figure the search ends where that greatest right
 * side lies left of the probe: no figure further back reaches it. A point
 * inside test over a path of many small figures looked at the bounds of every
 * figure for every probe. Figures whose bounds are not finite are kept at the
 * front and never end the search. The bounds of a figure grow when a vertex
 * outside them is inserted; the index is built again then, and given up for
 * the walk over all figures if that happens often. */
#define D2D_FIGURE_INDEX_MIN_FIGURES 16
#define D2D_FIGURE_INDEX_MAX_BUILDS 8

struct d2d_figure_index_entry
{
    size_t figure_idx;
    float left;
    float max_right;
};

struct d2d_figure_index
{
    struct d2d_figure_index_entry *entries;
    size_t count;
    unsigned int builds;
    BOOL valid;
};

static int __cdecl d2d_figure_index_entry_compare(const void *a, const void *b)
{
    const struct d2d_figure_index_entry *ea = a, *eb = b;

    return (ea->left > eb->left) - (ea->left < eb->left);
}

static BOOL d2d_rect_is_finite(const D2D1_RECT_F *rect)
{
    return isfinite(rect->left) && isfinite(rect->top) && isfinite(rect->right) && isfinite(rect->bottom);
}

static void d2d_figure_index_build(struct d2d_figure_index *index, const struct d2d_geometry *geometry)
{
    float max_right = -INFINITY;
    size_t i;

    index->valid = FALSE;
    if (geometry->u.path.figure_count < D2D_FIGURE_INDEX_MIN_FIGURES
            || index->builds >= D2D_FIGURE_INDEX_MAX_BUILDS)
        return;
    if (!index->entries && !(index->entries = malloc(geometry->u.path.figure_count * sizeof(*index->entries))))
        return;

    index->count = geometry->u.path.figure_count;
    for (i = 0; i < index->count; ++i)
    {
        const struct d2d_figure *figure = &geometry->u.path.figures[i];
        BOOL finite = d2d_rect_is_finite(&figure->bounds);

        index->entries[i].figure_idx = i;
        index->entries[i].left = finite ? figure->bounds.left : -INFINITY;
        index->entries[i].max_right = finite ? figure->bounds.right : INFINITY;
    }
    qsort(index->entries, index->count, sizeof(*index->entries), d2d_figure_index_entry_compare);
    for (i = 0; i < index->count; ++i)
    {
        max_right = max(max_right, index->entries[i].max_right);
        index->entries[i].max_right = max_right;
    }
    ++index->builds;
    index->valid = TRUE;
}

/* d2d_path_geometry_point_inside() over the figures the index yields. */
static BOOL d2d_figure_index_point_inside(struct d2d_figure_index *index, const struct d2d_geometry *geometry,
        const D2D1_POINT_2F *probe, BOOL triangles_only)
{
    unsigned int score = 0;
    size_t lo, hi, mid;

    if (!index->valid)
        d2d_figure_index_build(index, geometry);
    if (!index->valid)
        return d2d_path_geometry_point_inside(geometry, probe, triangles_only);

    /* A probe whose x is not a number crosses no edge, and none is found. */
    for (lo = 0, hi = index->count; lo < hi;)
    {
        mid = lo + (hi - lo) / 2;
        if (index->entries[mid].left <= probe->x)
            lo = mid + 1;
        else
            hi = mid;
    }
    while (lo--)
    {
        if (index->entries[lo].max_right < probe->x)
            break;
        d2d_figure_point_inside_score(geometry, &geometry->u.path.figures[index->entries[lo].figure_idx],
                probe, triangles_only, &score);
    }

    return geometry->u.path.fill_mode == D2D1_FILL_MODE_ALTERNATE ? score & 1 : score;
}

/* The figure edges the probe of a fill face is cast against, bucketed by rows
 * of the geometry's y-range. d2d_cdt_generate_faces() classifies every face of
 * the triangulation with d2d_path_geometry_point_inside(), a ray cast over all
 * figure edges, so a path of n vertices cost about 2n casts over n edges:
 * 3.3 s for a polyline of 32,000 points, all of it in that function. An edge
 * can only be crossed at a y within its own range, so each row holds the edges
 * that reach into it and a probe tests the edges of its row only. The tests
 * are the ones of d2d_path_geometry_point_inside(), figure bounds included,
 * merely in a different order, so every face is classified as before. */
struct d2d_fill_edge
{
    const D2D1_POINT_2F *p0, *p1;
    const struct d2d_figure *figure;
};

/* The edges of one figure in a row. The runs of a row are sorted like the
 * entries of struct d2d_figure_index. */
struct d2d_fill_edge_run
{
    const struct d2d_figure *figure;
    const struct d2d_fill_edge *first, *end;
    float left;
    float max_right;
};

struct d2d_fill_edge_rows
{
    struct d2d_fill_edge *edges;
    size_t *row_start;
    struct d2d_fill_edge_run *runs;
    size_t *run_start;
    size_t row_count;
    float top, bottom;
};

static int __cdecl d2d_fill_edge_run_compare(const void *a, const void *b)
{
    const struct d2d_fill_edge_run *ra = a, *rb = b;

    return (ra->left > rb->left) - (ra->left < rb->left);
}

static size_t d2d_fill_edge_rows_row(const struct d2d_fill_edge_rows *rows, float y)
{
    float f;

    /* A NaN y crosses no edge, whichever row is tested. */
    if (!(y > rows->top))
        return 0;
    if (!(y < rows->bottom))
        return rows->row_count - 1;
    f = (y - rows->top) / (rows->bottom - rows->top) * (float)rows->row_count;
    return min((size_t)f, rows->row_count - 1);
}

/* The rows an edge reaches into. An edge with a non-finite coordinate is put
 * into every row: d2d_path_geometry_point_inside() tests it for every probe,
 * and an infinite one can count. */
static void d2d_fill_edge_rows_range(const struct d2d_fill_edge_rows *rows,
        const D2D1_POINT_2F *p0, const D2D1_POINT_2F *p1, size_t *first, size_t *last)
{
    if (!isfinite(p0->x) || !isfinite(p0->y) || !isfinite(p1->x) || !isfinite(p1->y))
    {
        *first = 0;
        *last = rows->row_count - 1;
        return;
    }
    *first = d2d_fill_edge_rows_row(rows, min(p0->y, p1->y));
    *last = d2d_fill_edge_rows_row(rows, max(p0->y, p1->y));
}

static void d2d_fill_edge_rows_cleanup(struct d2d_fill_edge_rows *rows)
{
    free(rows->edges);
    free(rows->row_start);
    free(rows->runs);
    free(rows->run_start);
}

static BOOL d2d_fill_edge_rows_init(struct d2d_fill_edge_rows *rows, const struct d2d_geometry *geometry)
{
    size_t i, j, r, first, last, edge_count = 0, entry_count, largest, run_count;
    const struct d2d_figure *figure;
    size_t *cursor = NULL;

    memset(rows, 0, sizeof(*rows));
    rows->top = FLT_MAX;
    rows->bottom = -FLT_MAX;
    for (i = 0; i < geometry->u.path.figure_count; ++i)
    {
        figure = &geometry->u.path.figures[i];
        if (figure->flags & D2D_FIGURE_FLAG_HOLLOW)
            continue;
        for (j = 0; j < figure->vertex_count; ++j)
        {
            float y = figure->vertices[j].y;

            if (!isfinite(y))
                continue;
            rows->top = min(rows->top, y);
            rows->bottom = max(rows->bottom, y);
        }
        edge_count += figure->vertex_count;
    }
    if (!(rows->top < rows->bottom))
        rows->top = rows->bottom = 0.0f;

    /* Rows a few edges high. Long edges reach into many rows; if that makes
     * the table much larger than the edge count, use fewer. */
    rows->row_count = min(max(edge_count / 4, 1), 4096);
    for (;;)
    {
        if (!(rows->row_start = calloc(rows->row_count + 1, sizeof(*rows->row_start))))
        {
            ERR("Failed to allocate fill edge rows.\n");
            return FALSE;
        }
        for (i = 0; i < geometry->u.path.figure_count; ++i)
        {
            figure = &geometry->u.path.figures[i];
            if (figure->flags & D2D_FIGURE_FLAG_HOLLOW)
                continue;
            for (j = 0; j < figure->vertex_count; ++j)
            {
                d2d_fill_edge_rows_range(rows, &figure->vertices[j ? j - 1 : figure->vertex_count - 1],
                        &figure->vertices[j], &first, &last);
                for (r = first; r <= last; ++r)
                    ++rows->row_start[r + 1];
            }
        }
        for (r = 0, largest = 0; r < rows->row_count; ++r)
        {
            largest = max(largest, rows->row_start[r + 1]);
            rows->row_start[r + 1] += rows->row_start[r];
        }
        entry_count = rows->row_start[rows->row_count];
        if (rows->row_count == 1 || entry_count <= 8 * edge_count)
            break;
        free(rows->row_start);
        rows->row_count /= 2;
    }

    /* With most edges in one row, as for a polyline along a line, the table
     * saves nothing and its indirection costs a fifth; cast over the figures
     * directly then. */
    if (largest > entry_count / 2)
    {
        free(rows->row_start);
        rows->row_start = NULL;
        return FALSE;
    }

    if (!(rows->edges = malloc(max(entry_count, 1) * sizeof(*rows->edges)))
            || !(cursor = malloc(rows->row_count * sizeof(*cursor))))
    {
        ERR("Failed to allocate fill edge table.\n");
        free(cursor);
        d2d_fill_edge_rows_cleanup(rows);
        return FALSE;
    }
    memcpy(cursor, rows->row_start, rows->row_count * sizeof(*cursor));
    for (i = 0; i < geometry->u.path.figure_count; ++i)
    {
        figure = &geometry->u.path.figures[i];
        if (figure->flags & D2D_FIGURE_FLAG_HOLLOW)
            continue;
        for (j = 0; j < figure->vertex_count; ++j)
        {
            const D2D1_POINT_2F *p0 = &figure->vertices[j ? j - 1 : figure->vertex_count - 1];
            const D2D1_POINT_2F *p1 = &figure->vertices[j];

            d2d_fill_edge_rows_range(rows, p0, p1, &first, &last);
            for (r = first; r <= last; ++r)
            {
                struct d2d_fill_edge *e = &rows->edges[cursor[r]++];

                e->p0 = p0;
                e->p1 = p1;
                e->figure = figure;
            }
        }
    }
    free(cursor);

    /* The edges of a figure lie together in a row. */
    for (i = 0, run_count = 0; i < entry_count; ++i)
    {
        if (!i || rows->edges[i].figure != rows->edges[i - 1].figure)
            ++run_count;
    }
    /* A figure that ends one row and starts the next is two runs. */
    run_count += rows->row_count;
    if (!(rows->runs = malloc(run_count * sizeof(*rows->runs)))
            || !(rows->run_start = malloc((rows->row_count + 1) * sizeof(*rows->run_start))))
    {
        ERR("Failed to allocate fill edge runs.\n");
        d2d_fill_edge_rows_cleanup(rows);
        return FALSE;
    }
    for (r = 0, run_count = 0; r < rows->row_count; ++r)
    {
        struct d2d_fill_edge_run *run = NULL;
        float max_right = -INFINITY;

        rows->run_start[r] = run_count;
        for (i = rows->row_start[r]; i < rows->row_start[r + 1]; ++i)
        {
            const struct d2d_fill_edge *e = &rows->edges[i];

            if (!run || run->figure != e->figure)
            {
                BOOL finite = d2d_rect_is_finite(&e->figure->bounds);

                run = &rows->runs[run_count++];
                run->figure = e->figure;
                run->first = e;
                run->left = finite ? e->figure->bounds.left : -INFINITY;
                run->max_right = finite ? e->figure->bounds.right : INFINITY;
            }
            run->end = e + 1;
        }
        qsort(&rows->runs[rows->run_start[r]], run_count - rows->run_start[r], sizeof(*rows->runs),
                d2d_fill_edge_run_compare);
        for (i = rows->run_start[r]; i < run_count; ++i)
        {
            max_right = max(max_right, rows->runs[i].max_right);
            rows->runs[i].max_right = max_right;
        }
    }
    rows->run_start[rows->row_count] = run_count;

    return TRUE;
}

/* d2d_path_geometry_point_inside(geometry, probe, TRUE) over the edges of the
 * probe's row, for the figures whose bounds can hold the probe. */
static BOOL d2d_fill_edge_rows_point_inside(const struct d2d_geometry *geometry,
        const struct d2d_fill_edge_rows *rows, const D2D1_POINT_2F *probe)
{
    const struct d2d_fill_edge_run *runs, *run;
    const struct d2d_fill_edge *e;
    D2D1_POINT_2F v_p, v_probe;
    unsigned int score = 0;
    size_t r, lo, hi, mid;

    r = d2d_fill_edge_rows_row(rows, probe->y);
    runs = &rows->runs[rows->run_start[r]];
    for (lo = 0, hi = rows->run_start[r + 1] - rows->run_start[r]; lo < hi;)
    {
        mid = lo + (hi - lo) / 2;
        if (runs[mid].left <= probe->x)
            lo = mid + 1;
        else
            hi = mid;
    }
    while (lo--)
    {
        const struct d2d_figure *figure;

        run = &runs[lo];
        if (run->max_right < probe->x)
            break;

        /* The figure's bounds are checked once for the run, as for the
         * figure in d2d_path_geometry_point_inside(). */
        figure = run->figure;
        if (probe->x < figure->bounds.left || probe->x > figure->bounds.right
                || probe->y < figure->bounds.top || probe->y > figure->bounds.bottom)
            continue;

        for (e = run->first; e < run->end; ++e)
        {
            d2d_point_subtract(&v_p, e->p1, e->p0);
            d2d_point_subtract(&v_probe, probe, e->p0);

            if ((probe->y < e->p0->y) != (probe->y < e->p1->y) && v_probe.x < v_p.x * (v_probe.y / v_p.y))
            {
                if (geometry->u.path.fill_mode == D2D1_FILL_MODE_ALTERNATE || (probe->y < e->p0->y))
                    ++score;
                else
                    --score;
            }
        }
    }

    return geometry->u.path.fill_mode == D2D1_FILL_MODE_ALTERNATE ? score & 1 : score;
}

static BOOL d2d_path_geometry_add_fill_face(struct d2d_geometry *geometry, const struct d2d_cdt *cdt,
        const struct d2d_cdt_edge_ref *base_edge, const struct d2d_fill_edge_rows *rows)
{
    struct d2d_cdt_edge_ref tmp;
    struct d2d_face *face;
    D2D1_POINT_2F probe;

    if (cdt->edges[base_edge->idx].flags & D2D_CDT_EDGE_FLAG_VISITED(base_edge->r))
        return TRUE;

    if (!d2d_array_reserve((void **)&geometry->fill.faces, &geometry->fill.faces_size,
            geometry->fill.face_count + 1, sizeof(*geometry->fill.faces)))
    {
        ERR("Failed to grow faces array.\n");
        return FALSE;
    }

    face = &geometry->fill.faces[geometry->fill.face_count];

    /* It may seem tempting to use the center of the face as probe origin, but
     * multiplying by powers of two works much better for preserving accuracy. */

    tmp = *base_edge;
    cdt->edges[tmp.idx].flags |= D2D_CDT_EDGE_FLAG_VISITED(tmp.r);
    face->v[0] = d2d_cdt_edge_origin(cdt, &tmp);
    probe.x = cdt->vertices[d2d_cdt_edge_origin(cdt, &tmp)].x * 0.25f;
    probe.y = cdt->vertices[d2d_cdt_edge_origin(cdt, &tmp)].y * 0.25f;

    d2d_cdt_edge_next_left(cdt, &tmp, &tmp);
    cdt->edges[tmp.idx].flags |= D2D_CDT_EDGE_FLAG_VISITED(tmp.r);
    face->v[1] = d2d_cdt_edge_origin(cdt, &tmp);
    probe.x += cdt->vertices[d2d_cdt_edge_origin(cdt, &tmp)].x * 0.25f;
    probe.y += cdt->vertices[d2d_cdt_edge_origin(cdt, &tmp)].y * 0.25f;

    d2d_cdt_edge_next_left(cdt, &tmp, &tmp);
    cdt->edges[tmp.idx].flags |= D2D_CDT_EDGE_FLAG_VISITED(tmp.r);
    face->v[2] = d2d_cdt_edge_origin(cdt, &tmp);
    probe.x += cdt->vertices[d2d_cdt_edge_origin(cdt, &tmp)].x * 0.50f;
    probe.y += cdt->vertices[d2d_cdt_edge_origin(cdt, &tmp)].y * 0.50f;

    if (d2d_cdt_leftof(cdt, face->v[2], base_edge) && (rows ? d2d_fill_edge_rows_point_inside(geometry, rows, &probe)
            : d2d_path_geometry_point_inside(geometry, &probe, TRUE)))
        ++geometry->fill.face_count;

    return TRUE;
}

static BOOL d2d_cdt_generate_faces(const struct d2d_cdt *cdt, struct d2d_geometry *geometry)
{
    struct d2d_fill_edge_rows rows, *rows_ptr = &rows;
    struct d2d_cdt_edge_ref base_edge;
    size_t i;

    /* Without the table every probe is cast over all edges, as before. */
    if (!d2d_fill_edge_rows_init(&rows, geometry))
        rows_ptr = NULL;

    for (i = 0; i < cdt->edge_count; ++i)
    {
        if (cdt->edges[i].flags & D2D_CDT_EDGE_FLAG_FREED)
            continue;

        base_edge.idx = i;
        base_edge.r = 0;
        if (!d2d_path_geometry_add_fill_face(geometry, cdt, &base_edge, rows_ptr))
            goto fail;
        d2d_cdt_edge_sym(&base_edge, &base_edge);
        if (!d2d_path_geometry_add_fill_face(geometry, cdt, &base_edge, rows_ptr))
            goto fail;
    }

    if (rows_ptr)
        d2d_fill_edge_rows_cleanup(&rows);
    return TRUE;

fail:
    if (rows_ptr)
        d2d_fill_edge_rows_cleanup(&rows);
    free(geometry->fill.faces);
    geometry->fill.faces = NULL;
    geometry->fill.faces_size = 0;
    geometry->fill.face_count = 0;
    return FALSE;
}

/* Both loops below are bounded by the number of vertices: a face cannot have
 * more edges than there are vertices, and retriangulating the faces next to
 * one new edge cannot add more edges than that either. On degenerate input a
 * face walk that never returns to its start was seen to spin forever. */
static BOOL d2d_cdt_fixup(struct d2d_cdt *cdt, const struct d2d_cdt_edge_ref *base_edge)
{
    struct d2d_cdt_edge_ref *stack = NULL;
    size_t stack_count = 0, stack_capacity = 0, connects = 0;
    BOOL result = TRUE;

    if (!d2d_array_reserve((void **)&stack, &stack_capacity, 1, sizeof(*stack)))
    {
        ERR("Failed to allocate fixup stack.\n");
        return FALSE;
    }
    stack[stack_count++] = *base_edge;

    while (stack_count > 0)
    {
        struct d2d_cdt_edge_ref current_base = stack[--stack_count];
        struct d2d_cdt_edge_ref candidate, next, new_base;
        unsigned int count = 0;

        d2d_cdt_edge_next_left(cdt, &next, &current_base);
        if (next.idx == current_base.idx)
        {
            ERR("Degenerate face.\n");
            result = FALSE;
            break;
        }

        candidate = next;
        while (d2d_cdt_edge_destination(cdt, &next) != d2d_cdt_edge_origin(cdt, &current_base))
        {
            if (d2d_cdt_incircle(cdt, d2d_cdt_edge_origin(cdt, &current_base),
                    d2d_cdt_edge_destination(cdt, &current_base),
                    d2d_cdt_edge_destination(cdt, &candidate), d2d_cdt_edge_destination(cdt, &next)))
                candidate = next;
            d2d_cdt_edge_next_left(cdt, &next, &next);
            if (++count > cdt->vertex_count)
                break;
        }
        if (count > cdt->vertex_count)
        {
            static int once;
            if (!once++)
                FIXME("Face walk does not close.\n");
            result = FALSE;
            break;
        }

        if (count > 1)
        {
            if (++connects > cdt->vertex_count)
            {
                static int once;
                if (!once++)
                    FIXME("Too many edges added while restoring the triangulation.\n");
                result = FALSE;
                break;
            }
            d2d_cdt_edge_next_left(cdt, &next, &candidate);
            if (d2d_cdt_edge_destination(cdt, &next) == d2d_cdt_edge_origin(cdt, &current_base))
                d2d_cdt_edge_next_left(cdt, &next, &current_base);
            else
                next = current_base;
            if (!d2d_cdt_connect(cdt, &new_base, &candidate, &next))
            {
                result = FALSE;
                break;
            }
            if (!d2d_array_reserve((void **)&stack, &stack_capacity,
                    stack_count + 2, sizeof(*stack)))
            {
                ERR("Failed to grow fixup stack.\n");
                result = FALSE;
                break;
            }
            /* Push sym side first (processed second), then normal side (processed first). */
            d2d_cdt_edge_sym(&new_base, &new_base);
            stack[stack_count++] = new_base;
            d2d_cdt_edge_sym(&new_base, &new_base);
            stack[stack_count++] = new_base;
        }
    }

    free(stack);
    return result;
}

/* Walks from base_edge towards end_vertex and removes every edge the segment
 * crosses. On consistent geometry each edge is crossed at most once. With
 * duplicate and nearly collinear vertices the inexact orientation tests can
 * send the walk around in a circle instead: it then collected the same edges
 * again and again until memory ran out, destroyed an edge twice, or destroyed
 * an edge the caller connects to afterwards, and the triangulation was left
 * pointing at freed edges. An edge that comes up a second time, and a walk
 * that would destroy base_edge, keep or the edge it ends on, end the walk
 * without changing anything, and the caller skips the segment. */
static BOOL d2d_cdt_cut_edges(struct d2d_cdt *cdt, struct d2d_cdt_edge_ref *end_edge,
        const struct d2d_cdt_edge_ref *base_edge, const struct d2d_cdt_edge_ref *keep,
        size_t start_vertex, size_t end_vertex)
{
    struct d2d_cdt_edge_ref *destroy_stack = NULL;
    size_t destroy_count = 0, destroy_capacity = 0;
    struct d2d_cdt_edge_ref current = *base_edge;
    BOOL ret = TRUE;

    /* The caller destroys base_edge itself and connects to keep afterwards;
     * the walk must collect neither. */
    cdt->edges[base_edge->idx].flags |= D2D_CDT_EDGE_FLAG_CUT;
    cdt->edges[keep->idx].flags |= D2D_CDT_EDGE_FLAG_CUT;

    for (;;)
    {
        struct d2d_cdt_edge_ref next;
        float ccw;

        d2d_cdt_edge_next_left(cdt, &next, &current);
        if (d2d_cdt_edge_destination(cdt, &next) == end_vertex)
        {
            *end_edge = next;
            break;
        }

        ccw = d2d_cdt_ccw(cdt, d2d_cdt_edge_destination(cdt, &next), end_vertex, start_vertex);
        if (ccw == 0.0f)
        {
#ifndef D2D_NO_525_GUARDS
            /* The start vertex is collinear with itself. A walk that reaches
             * it has gone around rather than along the segment, and the
             * caller would connect the vertex to itself. */
            if (d2d_cdt_edge_destination(cdt, &next) == start_vertex)
            {
                static int once;
                if (!once++)
                    FIXME("Segment walk returns to its start vertex, skipping the segment.\n");
                ret = FALSE;
                break;
            }
#endif
            *end_edge = next;
            break;
        }

        if (ccw > 0.0f)
            d2d_cdt_edge_next_left(cdt, &next, &next);

        d2d_cdt_edge_sym(&next, &next);

        if (cdt->edges[next.idx].flags & D2D_CDT_EDGE_FLAG_CUT)
        {
            static int once;
            if (!once++)
                FIXME("Segment walk crosses an edge twice, skipping the segment.\n");
            ret = FALSE;
            break;
        }

        if (!d2d_array_reserve((void **)&destroy_stack, &destroy_capacity,
                destroy_count + 1, sizeof(*destroy_stack)))
        {
            ERR("Failed to grow destroy stack.\n");
            ret = FALSE;
            break;
        }
        cdt->edges[next.idx].flags |= D2D_CDT_EDGE_FLAG_CUT;
        destroy_stack[destroy_count++] = next;
        current = next;
    }

    /* The edge the walk ends on is connected to by the caller, so it must not
     * be one that is about to be destroyed. Ending on keep is fine. */
    if (ret && end_edge->idx != keep->idx && (cdt->edges[end_edge->idx].flags & D2D_CDT_EDGE_FLAG_CUT))
    {
        static int once;
        if (!once++)
            FIXME("Segment walk ends on a crossed edge, skipping the segment.\n");
        ret = FALSE;
    }

    cdt->edges[base_edge->idx].flags &= ~D2D_CDT_EDGE_FLAG_CUT;
    cdt->edges[keep->idx].flags &= ~D2D_CDT_EDGE_FLAG_CUT;
    if (!ret)
    {
        while (destroy_count > 0)
            cdt->edges[destroy_stack[--destroy_count].idx].flags &= ~D2D_CDT_EDGE_FLAG_CUT;
    }
    while (destroy_count > 0)
        d2d_cdt_destroy_edge(cdt, &destroy_stack[--destroy_count]);

    free(destroy_stack);
    return ret;
}

static BOOL d2d_cdt_insert_segment(struct d2d_cdt *cdt, struct d2d_geometry *geometry,
        const struct d2d_cdt_edge_ref *origin, struct d2d_cdt_edge_ref *edge, size_t end_vertex)
{
    struct d2d_cdt_edge_ref current_origin = *origin;
    size_t last_origin_vtx = ~(size_t)0;
    size_t collinear_steps = 0, steps = 0;

    for (;;)
    {
        struct d2d_cdt_edge_ref base_edge, current, new_origin, next, target;
        size_t current_destination, current_origin_vtx, ring = 0;

        /* Every pass continues from a vertex further along the segment, so
         * there cannot be more passes than vertices. More means the passes
         * go around in a circle on degenerate input. */
        if (++steps > cdt->vertex_count)
        {
            static int once;
            if (!once++)
                FIXME("Segment insertion does not advance, skipping the segment.\n");
            return FALSE;
        }

        for (current = current_origin;; current = next)
        {
            /* The edges around a vertex form a ring of at most edge_count
             * edges; a walk that does not come back has run into a damaged
             * triangulation. */
            if (++ring > cdt->edge_count)
            {
                static int once;
                if (!once++)
                    FIXME("Edge ring around a vertex does not close.\n");
                return FALSE;
            }
            d2d_cdt_edge_next_origin(cdt, &next, &current);

            current_destination = d2d_cdt_edge_destination(cdt, &current);
            if (current_destination == end_vertex)
            {
                d2d_cdt_edge_sym(edge, &current);
                return TRUE;
            }

            current_origin_vtx = d2d_cdt_edge_origin(cdt, &current);
            if (d2d_cdt_ccw(cdt, end_vertex, current_origin_vtx, current_destination) == 0.0f
                    && (cdt->vertices[current_destination].x > cdt->vertices[current_origin_vtx].x)
                    == (cdt->vertices[end_vertex].x > cdt->vertices[current_origin_vtx].x)
                    && (cdt->vertices[current_destination].y > cdt->vertices[current_origin_vtx].y)
                    == (cdt->vertices[end_vertex].y > cdt->vertices[current_origin_vtx].y))
            {
                /* Cycle detection: if we revisit the same origin vertex via
                 * collinear edges, we are stuck in a loop. */
                if (current_destination == last_origin_vtx)
                {
                    static int once;
                    if (!once++)
                        FIXME("Collinear cycle detected, aborting.\n");
                    return FALSE;
                }
                last_origin_vtx = current_origin_vtx;
                if (++collinear_steps > cdt->edge_count)
                {
                    static int once2;
                    if (!once2++)
                        FIXME("Too many collinear steps (%lu), aborting.\n",
                            (unsigned long)collinear_steps);
                    return FALSE;
                }
                d2d_cdt_edge_sym(&new_origin, &current);
                current_origin = new_origin;
                goto next_segment;
            }

            if (d2d_cdt_rightof(cdt, end_vertex, &next) && d2d_cdt_leftof(cdt, end_vertex, &current))
            {
#ifndef D2D_NO_525_GUARDS
                struct d2d_cdt_edge_ref third;
#endif

                d2d_cdt_edge_next_left(cdt, &base_edge, &current);
#ifndef D2D_NO_525_GUARDS
                /* The segment leaves the vertex between current and next,
                 * so the face to the left of current has to be the triangle
                 * of the three, with the segment crossing its far edge. On a
                 * triangulation that an earlier failure left inconsistent
                 * the ring says otherwise, and the walk that cut edges along
                 * the far edge then went around the whole outline and
                 * connected the vertex to itself. */
                d2d_cdt_edge_next_left(cdt, &third, &base_edge);
                if (d2d_cdt_edge_destination(cdt, &base_edge) != d2d_cdt_edge_destination(cdt, &next)
                        || d2d_cdt_edge_destination(cdt, &third) != current_origin_vtx
                        || !d2d_cdt_rightof(cdt, end_vertex, &base_edge))
                {
                    static int once;
                    if (!once++)
                        FIXME("Sector is not a triangle crossed by the segment, skipping the segment.\n");
                    return FALSE;
                }
#endif

                d2d_cdt_edge_sym(&base_edge, &base_edge);
                if (!d2d_cdt_cut_edges(cdt, &target, &base_edge, &current,
                        d2d_cdt_edge_origin(cdt, &current_origin), end_vertex))
                    return FALSE;
                d2d_cdt_destroy_edge(cdt, &base_edge);

                if (!d2d_cdt_connect(cdt, &base_edge, &target, &current))
                    return FALSE;
                *edge = base_edge;
                if (!d2d_cdt_fixup(cdt, &base_edge))
                    return FALSE;
                d2d_cdt_edge_sym(&base_edge, &base_edge);
                if (!d2d_cdt_fixup(cdt, &base_edge))
                    return FALSE;

                if (d2d_cdt_edge_origin(cdt, edge) == end_vertex)
                    return TRUE;
                current_origin = *edge;
                goto next_segment;
            }

            if (next.idx == current_origin.idx)
            {
                static int once;
                if (!once++)
                    FIXME("Triangle not found.\n");
                return FALSE;
            }
        }
    next_segment:
        continue;
    }
}

/* The edge with the lowest index leaving the vertex, as a scan over the edges
 * finds it. The table in the cdt holds it for every vertex, filled by one pass
 * here and kept by d2d_cdt_edge_set_origin(), d2d_cdt_edge_set_destination()
 * and d2d_cdt_destroy_edge() while constraints are inserted; an entry that
 * was invalidated is renewed by a scan. Scanning all edges for every figure
 * made a path of many small figures quadratic in its size. */
static BOOL d2d_cdt_find_vertex_edge(const struct d2d_cdt *cdt, size_t vertex, struct d2d_cdt_edge_ref *edge)
{
    size_t k;

    *edge = cdt->vertex_edge[vertex];
    if (edge->idx < cdt->edge_count && !(cdt->edges[edge->idx].flags & D2D_CDT_EDGE_FLAG_FREED)
            && d2d_cdt_edge_origin(cdt, edge) == vertex)
        return TRUE;

    for (k = 0; k < cdt->edge_count; ++k)
    {
        if (cdt->edges[k].flags & D2D_CDT_EDGE_FLAG_FREED)
            continue;

        edge->idx = k;
        edge->r = 0;
        if (d2d_cdt_edge_origin(cdt, edge) == vertex)
            break;
        d2d_cdt_edge_sym(edge, edge);
        if (d2d_cdt_edge_origin(cdt, edge) == vertex)
            break;
    }
    if (k == cdt->edge_count)
        return FALSE;

    cdt->vertex_edge[vertex] = *edge;
    return TRUE;
}

static BOOL d2d_cdt_insert_segments(struct d2d_cdt *cdt, struct d2d_geometry *geometry)
{
    size_t start_vertex, end_vertex, i, j, k;
    struct d2d_cdt_edge_ref edge, new_edge;
    const struct d2d_figure *figure;
    const D2D1_POINT_2F *p;
    BOOL edge_valid;

    if (!(cdt->vertex_edge = malloc(cdt->vertex_count * sizeof(*cdt->vertex_edge))))
    {
        ERR("Failed to allocate vertex edge table.\n");
        return FALSE;
    }
    for (k = 0; k < cdt->vertex_count; ++k)
        cdt->vertex_edge[k].idx = ~(size_t)0;
    for (k = 0; k < cdt->edge_count; ++k)
    {
        if (cdt->edges[k].flags & D2D_CDT_EDGE_FLAG_FREED)
            continue;
        d2d_cdt_vertex_edge_update(cdt, k, cdt->edges[k].vertex[0]);
        d2d_cdt_vertex_edge_update(cdt, k, cdt->edges[k].vertex[1]);
    }

    for (i = 0; i < geometry->u.path.figure_count; ++i)
    {
        figure = &geometry->u.path.figures[i];

        if (figure->flags & D2D_FIGURE_FLAG_HOLLOW)
            continue;

        /* Degenerate figure. */
        if (figure->vertex_count < 2)
            continue;

        p = bsearch(&figure->vertices[figure->vertex_count - 1], cdt->vertices,
                geometry->fill.vertex_count, sizeof(*p), d2d_cdt_compare_vertices);
        start_vertex = p - cdt->vertices;

        edge_valid = d2d_cdt_find_vertex_edge(cdt, start_vertex, &edge);

        for (j = 0; j < figure->vertex_count; start_vertex = end_vertex, ++j)
        {
            p = bsearch(&figure->vertices[j], cdt->vertices,
                    geometry->fill.vertex_count, sizeof(*p), d2d_cdt_compare_vertices);
            end_vertex = p - cdt->vertices;

            if (start_vertex == end_vertex)
                continue;

            /* A vertex without an edge, left behind by a skipped constraint
             * on a degenerate path, cannot start a segment. Skip the segments
             * that start there rather than failing the whole path: Windows
             * closes such paths, and the faces are classified by the point
             * in them, not by the constraints, so the fill is only off along
             * the skipped segments. */
            if (!edge_valid && !(edge_valid = d2d_cdt_find_vertex_edge(cdt, start_vertex, &edge)))
            {
                static int once;
                if (!once++)
                    FIXME("No edge at a vertex, skipping the segments starting there.\n");
                continue;
            }

            if (!d2d_cdt_insert_segment(cdt, geometry, &edge, &new_edge, end_vertex))
            {
                /* Skip this constraint edge rather than aborting the entire
                 * triangulation. Find an edge starting at end_vertex so we
                 * can continue with the next segment. */
                edge_valid = d2d_cdt_find_vertex_edge(cdt, end_vertex, &edge);
                continue;
            }
            edge = new_edge;
        }
    }
    free(cdt->vertex_edge);
    cdt->vertex_edge = NULL;
    return TRUE;
}

static BOOL d2d_geometry_intersections_add(struct d2d_geometry_intersections *i,
        const struct d2d_segment_idx *segment_idx, float t, D2D1_POINT_2F p)
{
    struct d2d_geometry_intersection *intersection;

    if (!d2d_array_reserve((void **)&i->intersections, &i->intersections_size,
            i->intersection_count + 1, sizeof(*i->intersections)))
    {
        ERR("Failed to grow intersections array.\n");
        return FALSE;
    }

    intersection = &i->intersections[i->intersection_count++];
    intersection->figure_idx = segment_idx->figure_idx;
    intersection->vertex_idx = segment_idx->vertex_idx;
    intersection->control_idx = segment_idx->control_idx;
    intersection->t = t;
    intersection->p = p;

    return TRUE;
}

static int __cdecl d2d_geometry_intersections_compare(const void *a, const void *b)
{
    const struct d2d_geometry_intersection *i0 = a;
    const struct d2d_geometry_intersection *i1 = b;

    if (i0->figure_idx != i1->figure_idx)
        return i0->figure_idx - i1->figure_idx;
    if (i0->vertex_idx != i1->vertex_idx)
        return i0->vertex_idx - i1->vertex_idx;
    if (i0->t != i1->t)
        return i0->t > i1->t ? 1 : -1;
    /* Two segments that cross a third at the same parameter give two points
     * that differ in their last bits. Which of them is inserted first, or
     * kept, must not depend on the order the crossings were found in. */
    if (i0->p.x != i1->p.x)
        return i0->p.x > i1->p.x ? 1 : -1;
    if (i0->p.y != i1->p.y)
        return i0->p.y > i1->p.y ? 1 : -1;
    return 0;
}

static BOOL d2d_geometry_intersect_line_line(struct d2d_geometry *geometry,
        struct d2d_geometry_intersections *intersections, const struct d2d_segment_idx *idx_p,
        const struct d2d_segment_idx *idx_q)
{
    D2D1_POINT_2F v_p, v_q, v_qp, intersection;
    const D2D1_POINT_2F *p[2], *q[2];
    const struct d2d_figure *figure;
    float s, t, det;
    size_t next;

    figure = &geometry->u.path.figures[idx_p->figure_idx];
    p[0] = &figure->vertices[idx_p->vertex_idx];
    next = idx_p->vertex_idx + 1;
    if (next == figure->vertex_count)
        next = 0;
    p[1] = &figure->vertices[next];

    figure = &geometry->u.path.figures[idx_q->figure_idx];
    q[0] = &figure->vertices[idx_q->vertex_idx];
    next = idx_q->vertex_idx + 1;
    if (next == figure->vertex_count)
        next = 0;
    q[1] = &figure->vertices[next];

    d2d_point_subtract(&v_p, p[1], p[0]);
    d2d_point_subtract(&v_q, q[1], q[0]);
    d2d_point_subtract(&v_qp, p[0], q[0]);

    det = v_p.x * v_q.y - v_p.y * v_q.x;
    if (det == 0.0f)
        return TRUE;

    s = (v_q.x * v_qp.y - v_q.y * v_qp.x) / det;
    t = (v_p.x * v_qp.y - v_p.y * v_qp.x) / det;

    if (!(s >= 0.0f && s <= 1.0f && t >= 0.0f && t <= 1.0f))
        return TRUE;

    intersection.x = p[0]->x + v_p.x * s;
    intersection.y = p[0]->y + v_p.y * s;

    if (s > 0.0f && s < 1.0f && !d2d_geometry_intersections_add(intersections, idx_p, s, intersection))
        return FALSE;

    if (t > 0.0f && t < 1.0f && !d2d_geometry_intersections_add(intersections, idx_q, t, intersection))
        return FALSE;

    return TRUE;
}

static BOOL d2d_geometry_add_bezier_line_intersections(struct d2d_geometry *geometry,
        struct d2d_geometry_intersections *intersections, const struct d2d_segment_idx *idx_p,
        const D2D1_POINT_2F **p, const struct d2d_segment_idx *idx_q, const D2D1_POINT_2F **q, float s)
{
    D2D1_POINT_2F intersection;
    float t;

    d2d_point_calculate_bezier(&intersection, p[0], p[1], p[2], s);
    if (fabsf(q[1]->x - q[0]->x) > fabsf(q[1]->y - q[0]->y))
        t = (intersection.x - q[0]->x) / (q[1]->x - q[0]->x);
    else
        t = (intersection.y - q[0]->y) / (q[1]->y - q[0]->y);
    /* Written so that a NaN is rejected too: a line of zero length, two
     * consecutive identical points, divides zero by zero here, and the
     * intersection then went into the figure as a NaN vertex, which sorted
     * after every other vertex and left the triangulation contradicting
     * itself. Every failed Close() of a million random integer paths came
     * from such a vertex. */
    if (!(t >= 0.0f && t <= 1.0f))
        return TRUE;

    d2d_point_lerp(&intersection, q[0], q[1], t);

    if (s > 0.0f && s < 1.0f && !d2d_geometry_intersections_add(intersections, idx_p, s, intersection))
        return FALSE;

    if (t > 0.0f && t < 1.0f && !d2d_geometry_intersections_add(intersections, idx_q, t, intersection))
        return FALSE;

    return TRUE;
}

static BOOL d2d_geometry_intersect_bezier_line(struct d2d_geometry *geometry,
        struct d2d_geometry_intersections *intersections,
        const struct d2d_segment_idx *idx_p, const struct d2d_segment_idx *idx_q)
{
    const D2D1_POINT_2F *p[3], *q[2];
    const struct d2d_figure *figure;
    float y[3], root, theta, d, e;
    size_t next;

    figure = &geometry->u.path.figures[idx_p->figure_idx];
    p[0] = &figure->vertices[idx_p->vertex_idx];
    p[1] = &figure->bezier_controls[idx_p->control_idx];
    next = idx_p->vertex_idx + 1;
    p[2] = &figure->vertices[next];

    figure = &geometry->u.path.figures[idx_q->figure_idx];
    q[0] = &figure->vertices[idx_q->vertex_idx];
    next = idx_q->vertex_idx + 1;
    if (next == figure->vertex_count)
        next = 0;
    q[1] = &figure->vertices[next];

    /* Align the line with x-axis. */
    theta = -atan2f(q[1]->y - q[0]->y, q[1]->x - q[0]->x);
    y[0] = (p[0]->x - q[0]->x) * sinf(theta) + (p[0]->y - q[0]->y) * cosf(theta);
    y[1] = (p[1]->x - q[0]->x) * sinf(theta) + (p[1]->y - q[0]->y) * cosf(theta);
    y[2] = (p[2]->x - q[0]->x) * sinf(theta) + (p[2]->y - q[0]->y) * cosf(theta);

    /* Intersect the transformed curve with the x-axis.
     *
     * f(t) = (1 - t)²P₀ + 2(1 - t)tP₁ + t²P₂
     *      = (P₀ - 2P₁ + P₂)t² + 2(P₁ - P₀)t + P₀
     *
     * a = P₀ - 2P₁ + P₂
     * b = 2(P₁ - P₀)
     * c = P₀
     *
     * f(t) = 0
     * t = (-b ± √(b² - 4ac)) / 2a
     *   = (-2(P₁ - P₀) ± √((2(P₁ - P₀))² - 4((P₀ - 2P₁ + P₂)P₀))) / 2(P₀ - 2P₁ + P₂)
     *   = (2P₀ - 2P₁ ± √(4P₀² + 4P₁² - 8P₀P₁ - 4P₀² + 8P₀P₁ - 4P₀P₂)) / (2P₀ - 4P₁ + 2P₂)
     *   = (P₀ - P₁ ± √(P₁² - P₀P₂)) / (P₀ - 2P₁ + P₂) */

    d = y[0] - 2 * y[1] + y[2];
    if (d == 0.0f)
    {
        /* P₀ - 2P₁ + P₂ = 0
         * f(t) = (P₀ - 2P₁ + P₂)t² + 2(P₁ - P₀)t + P₀ = 0
         * t = -P₀ / 2(P₁ - P₀) */
        root = -y[0] / (2.0f * (y[1] - y[0]));
        if (!(root >= 0.0f && root <= 1.0f))
            return TRUE;

        return d2d_geometry_add_bezier_line_intersections(geometry, intersections, idx_p, p, idx_q, q, root);
    }

    e = y[1] * y[1] - y[0] * y[2];
    if (e < 0.0f)
        return TRUE;

    root = (y[0] - y[1] + sqrtf(e)) / d;
    if (root >= 0.0f && root <= 1.0f && !d2d_geometry_add_bezier_line_intersections(geometry,
            intersections, idx_p, p, idx_q, q, root))
        return FALSE;

    root = (y[0] - y[1] - sqrtf(e)) / d;
    if (root >= 0.0f && root <= 1.0f && !d2d_geometry_add_bezier_line_intersections(geometry,
            intersections, idx_p, p, idx_q, q, root))
        return FALSE;

    return TRUE;
}

/* The tolerance within which two points of curve segments count as the same:
 * a fraction of a DIP well below anything rasterisation resolves, scaled with
 * the coordinate magnitude so that float rounding in the caller's own
 * conversion (a cubic converted twice into the same quadratics) does not
 * defeat the test. */
static float d2d_point_tolerance(const D2D1_POINT_2F *p)
{
    return 1e-4f * fmaxf(1.0f, fmaxf(fabsf(p->x), fabsf(p->y)));
}

static BOOL d2d_point_approx_equal(const D2D1_POINT_2F *a, const D2D1_POINT_2F *b)
{
    float eps = d2d_point_tolerance(a);

    return fabsf(a->x - b->x) <= eps && fabsf(a->y - b->y) <= eps;
}

static BOOL d2d_point_within(const D2D1_POINT_2F *a, const D2D1_POINT_2F *b, float limit)
{
    return fabsf(a->x - b->x) <= limit && fabsf(a->y - b->y) <= limit;
}

/* The larger side of the bounds of a control triangle. */
static float d2d_bezier_segment_extent(const D2D1_POINT_2F *const p[3])
{
    float w = max(p[0]->x, max(p[1]->x, p[2]->x)) - min(p[0]->x, min(p[1]->x, p[2]->x));
    float h = max(p[0]->y, max(p[1]->y, p[2]->y)) - min(p[0]->y, min(p[1]->y, p[2]->y));

    return max(w, h);
}

/* Two quadratic segments describe the same curve, possibly traversed in
 * opposite directions: their points lie within the tolerance of
 * d2d_point_tolerance(), and within a thousandth of the size of the smaller
 * segment.
 *
 * The second bound keeps apart what merely lies close together. The
 * tolerance grows with the coordinate, 0.0256 at x 256, and the two sides of
 * a figure thinner than that are not an arc and its reverse, nor are the
 * neighbouring pieces of a curve that was split down to that size the same
 * piece. Taken for coincident, the two arcs of a figure 2 wide and 0.036 high
 * at x 254 got no curve triangles and were not split against each other,
 * although their control triangles overlap at the tips of the figure, where
 * its first and last point lie one float apart; the chords then crossed,
 * the triangulation cut one constraint with the other, and the figure was
 * filled without its ends and with a triangle reaching its neighbour.
 * Segments that do run along each other differ by far less than a
 * thousandth of their size: the stroke caps shared between figures, which
 * this test is for, are identical. */
static BOOL d2d_bezier_segments_coincide(const D2D1_POINT_2F *const p[3], const D2D1_POINT_2F *const q[3])
{
    BOOL same, reverse;
    float limit;

    if (!d2d_point_approx_equal(p[1], q[1]))
        return FALSE;
    same = d2d_point_approx_equal(p[0], q[0]) && d2d_point_approx_equal(p[2], q[2]);
    reverse = d2d_point_approx_equal(p[0], q[2]) && d2d_point_approx_equal(p[2], q[0]);
    if (!same && !reverse)
        return FALSE;

    limit = 1e-3f * min(d2d_bezier_segment_extent(p), d2d_bezier_segment_extent(q));
    if (!d2d_point_within(p[1], q[1], limit))
        return FALSE;
    if (same && d2d_point_within(p[0], q[0], limit) && d2d_point_within(p[2], q[2], limit))
        return TRUE;
    return reverse && d2d_point_within(p[0], q[2], limit) && d2d_point_within(p[2], q[0], limit);
}

/* Whether the segments p0-p1 and q0-q1 cross or touch. Collinear segments do
 * not count, just like parallel lines in d2d_geometry_intersect_line_line(). */
static BOOL d2d_point_segments_cross(const D2D1_POINT_2F *p0, const D2D1_POINT_2F *p1,
        const D2D1_POINT_2F *q0, const D2D1_POINT_2F *q1)
{
    float a, b, c, d;

    a = d2d_point_ccw(q0, q1, p0);
    b = d2d_point_ccw(q0, q1, p1);
    if ((a > 0.0f && b > 0.0f) || (a < 0.0f && b < 0.0f))
        return FALSE;

    c = d2d_point_ccw(p0, p1, q0);
    d = d2d_point_ccw(p0, p1, q1);
    if ((c > 0.0f && d > 0.0f) || (c < 0.0f && d < 0.0f))
        return FALSE;

    return a != 0.0f || b != 0.0f;
}

/* Whether the segment q0-q1 runs along the line through p0 and p1, within the
 * rounding of the coordinates: both of its end points lie no further from the
 * line than a few ULPs of the coordinate magnitude, or p0-p1 is itself that
 * short. A cubic whose end point coincides with its last control point, or
 * with its start point, folds back along a straight line, and its pieces run
 * over each other. The leaf points of two such pieces are rounded onto either
 * side of the shared line, so d2d_point_segments_cross() found a crossing in
 * about every other leaf, and one such cubic became 432 segments. */
static BOOL d2d_point_segment_along(const D2D1_POINT_2F *p0, const D2D1_POINT_2F *p1,
        const D2D1_POINT_2F *q0, const D2D1_POINT_2F *q1)
{
    float eps = 1e-6f * fmaxf(1.0f, fmaxf(fabsf(p0->x), fabsf(p0->y)));
    float len = sqrtf((p1->x - p0->x) * (p1->x - p0->x) + (p1->y - p0->y) * (p1->y - p0->y));

    if (len <= eps)
        return TRUE;

    return fabsf(d2d_point_ccw(p0, p1, q0)) <= eps * len && fabsf(d2d_point_ccw(p0, p1, q1)) <= eps * len;
}

static BOOL d2d_geometry_intersect_bezier_bezier(struct d2d_geometry *geometry,
        struct d2d_geometry_intersections *intersections,
        const struct d2d_segment_idx *idx_p, float start_p, float end_p,
        const struct d2d_segment_idx *idx_q, float start_q, float end_q)
{
    D2D1_POINT_2F intersection, p_start, p_end, q_start, q_end;
    const D2D1_POINT_2F *p[3], *q[3];
    const struct d2d_figure *figure;
    D2D_RECT_F p_bounds, q_bounds;
    float centre_p, centre_q;
    size_t next;

    figure = &geometry->u.path.figures[idx_p->figure_idx];
    p[0] = &figure->vertices[idx_p->vertex_idx];
    p[1] = &figure->bezier_controls[idx_p->control_idx];
    next = idx_p->vertex_idx + 1;
    p[2] = &figure->vertices[next];

    figure = &geometry->u.path.figures[idx_q->figure_idx];
    q[0] = &figure->vertices[idx_q->vertex_idx];
    q[1] = &figure->bezier_controls[idx_q->control_idx];
    next = idx_q->vertex_idx + 1;
    q[2] = &figure->vertices[next];

    d2d_rect_get_bezier_segment_bounds(&p_bounds, p[0], p[1], p[2], start_p, end_p);
    d2d_rect_get_bezier_segment_bounds(&q_bounds, q[0], q[1], q[2], start_q, end_q);

    if (!d2d_rect_check_overlap(&p_bounds, &q_bounds))
        return TRUE;

    /* Coincident segments never cross, so there is no intersection to report,
     * just like d2d_geometry_intersect_line_line() reports none for parallel
     * lines. Subdividing them instead finds an overlap in all four sub-pairs on
     * every level, visits 4^10 leaves before the termination below and adds
     * about two million duplicate intersections, all but a thousand of which
     * d2d_geometry_apply_intersections() throws away again: a 13 DIP icon whose
     * figures share a stroke cap took over a second to close. */
    if (start_p == 0.0f && end_p == 1.0f && start_q == 0.0f && end_q == 1.0f
            && d2d_bezier_segments_coincide(p, q))
        return TRUE;

    centre_p = (start_p + end_p) / 2.0f;
    centre_q = (start_q + end_q) / 2.0f;

    if (end_p - start_p < 1e-3f)
    {
        /* Overlapping bounds are not a crossing yet. Two curves that run along
         * each other closer than the size of a leaf, such as the round caps of
         * strokes meeting at a point, which lie on the same circle, overlap in
         * every leaf along the shared stretch. Reporting each of those split
         * both curves about every other leaf: the caps at the tip of a 1 DIP
         * wide arrow icon became about 2100 pieces, and the pairwise passes
         * after this one took 70 ms to close the path. Only report the leaves
         * in which the two pieces actually cross. */
        d2d_point_calculate_bezier(&p_start, p[0], p[1], p[2], start_p);
        d2d_point_calculate_bezier(&p_end, p[0], p[1], p[2], end_p);
        d2d_point_calculate_bezier(&q_start, q[0], q[1], q[2], start_q);
        d2d_point_calculate_bezier(&q_end, q[0], q[1], q[2], end_q);
        if (d2d_point_segment_along(&p_start, &p_end, &q_start, &q_end)
                || d2d_point_segment_along(&q_start, &q_end, &p_start, &p_end))
            return TRUE;
        if (!d2d_point_segments_cross(&p_start, &p_end, &q_start, &q_end))
            return TRUE;

        d2d_point_calculate_bezier(&intersection, p[0], p[1], p[2], centre_p);
        if (start_p > 0.0f && end_p < 1.0f && !d2d_geometry_intersections_add(intersections,
                idx_p, centre_p, intersection))
            return FALSE;
        if (start_q > 0.0f && end_q < 1.0f && !d2d_geometry_intersections_add(intersections,
                idx_q, centre_q, intersection))
            return FALSE;
        return TRUE;
    }

    if (!d2d_geometry_intersect_bezier_bezier(geometry, intersections,
            idx_p, start_p, centre_p, idx_q, start_q, centre_q))
        return FALSE;
    if (!d2d_geometry_intersect_bezier_bezier(geometry, intersections,
            idx_p, start_p, centre_p, idx_q, centre_q, end_q))
        return FALSE;
    if (!d2d_geometry_intersect_bezier_bezier(geometry, intersections,
            idx_p, centre_p, end_p, idx_q, start_q, centre_q))
        return FALSE;
    if (!d2d_geometry_intersect_bezier_bezier(geometry, intersections,
            idx_p, centre_p, end_p, idx_q, centre_q, end_q))
        return FALSE;

    return TRUE;
}

static BOOL d2d_geometry_apply_intersections(struct d2d_geometry *geometry,
        struct d2d_geometry_intersections *intersections)
{
    size_t vertex_offset, control_offset, next, i;
    struct d2d_geometry_intersection *inter;
    enum d2d_vertex_type vertex_type;
    const D2D1_POINT_2F *p[3];
    struct d2d_figure *figure;
    D2D1_POINT_2F q[2];
    float t, t_prev;

    for (i = 0; i < intersections->intersection_count; ++i)
    {
        inter = &intersections->intersections[i];
        if (!i || inter->figure_idx != intersections->intersections[i - 1].figure_idx)
            vertex_offset = control_offset = 0;

        figure = &geometry->u.path.figures[inter->figure_idx];
        vertex_type = figure->vertex_types[inter->vertex_idx + vertex_offset];
        if (!d2d_vertex_type_is_bezier(vertex_type))
        {
            if (!d2d_figure_insert_vertex(&geometry->u.path.figures[inter->figure_idx],
                    inter->vertex_idx + vertex_offset + 1, inter->p))
                return FALSE;
            ++vertex_offset;
            continue;
        }

        t = inter->t;
        if (i && inter->figure_idx == intersections->intersections[i - 1].figure_idx
                && inter->vertex_idx == intersections->intersections[i - 1].vertex_idx)
        {
            t_prev = intersections->intersections[i - 1].t;
            if (t - t_prev < 1e-3f)
            {
                inter->t = intersections->intersections[i - 1].t;
                continue;
            }
            t = (t - t_prev) / (1.0f - t_prev);
        }

        p[0] = &figure->vertices[inter->vertex_idx + vertex_offset];
        p[1] = &figure->bezier_controls[inter->control_idx + control_offset];
        next = inter->vertex_idx + vertex_offset + 1;
        p[2] = &figure->vertices[next];

        d2d_point_lerp(&q[0], p[0], p[1], t);
        d2d_point_lerp(&q[1], p[1], p[2], t);

        figure->bezier_controls[inter->control_idx + control_offset] = q[0];
        if (!(d2d_figure_insert_bezier_controls(figure, inter->control_idx + control_offset + 1, 1, &q[1])))
            return FALSE;
        ++control_offset;

        if (!(d2d_figure_insert_vertex(figure, inter->vertex_idx + vertex_offset + 1, inter->p)))
            return FALSE;
        figure->vertex_types[inter->vertex_idx + vertex_offset + 1] = D2D_VERTEX_TYPE_SPLIT_BEZIER;
        ++vertex_offset;
    }

    return TRUE;
}


/* ---- Grid-accelerated self-intersection infrastructure (Phase 1) ---- */

struct d2d_segment_desc
{
    struct d2d_segment_idx idx;
    enum d2d_vertex_type type;
    D2D_RECT_F bounds;
    size_t flat_idx;  /* global segment index across all figures */
};

struct d2d_grid_entry
{
    size_t segment_idx;  /* index into segment_descs[] */
    size_t next;         /* next entry in this cell, SIZE_MAX = end */
};

#define D2D_GRID_MAX_SIDE 65536
#define D2D_GRID_MAX_CELLS (1u << 20)

struct d2d_grid
{
    size_t *cells;                    /* cells[row * cols + col] = first grid_entry index */
    struct d2d_grid_entry *entries;
    size_t entry_count;
    size_t entry_capacity;
    size_t cols, rows;
    float cell_w, cell_h;
    float origin_x, origin_y;
};

static void d2d_segment_get_line_bounds(D2D_RECT_F *bounds,
        const D2D1_POINT_2F *p0, const D2D1_POINT_2F *p1)
{
    bounds->left   = min(p0->x, p1->x);
    bounds->top    = min(p0->y, p1->y);
    bounds->right  = max(p0->x, p1->x);
    bounds->bottom = max(p0->y, p1->y);
}

static BOOL d2d_grid_init(struct d2d_grid *grid, const D2D_RECT_F *total_bounds,
        size_t segment_count)
{
    float width, height, aspect;
    size_t grid_size, i;

    width  = total_bounds->right - total_bounds->left;
    height = total_bounds->bottom - total_bounds->top;

    if (width < 1e-6f) width = 1.0f;
    if (height < 1e-6f) height = 1.0f;

    /* Target ~4 segments per cell on average.
     * cell_count ≈ segment_count / 4, distributed by aspect ratio. */
    if (segment_count < 16)
    {
        grid->cols = 1;
        grid->rows = 1;
    }
    else
    {
        /* The cells follow the aspect ratio of the path without a fixed cap per
         * side. With at most 256 columns, a waveform 8,000 times as wide as high
         * (Serum 2's zoomed oscillator view, 1.5 million vertices) got 256 cells
         * of thousands of segments each, tested pairwise: 12 s per Close()
         * (wine-dev issue 572). The total stays bounded to keep the cell array
         * small. */
        float target_cells = min((float)segment_count / 4.0f, (float)D2D_GRID_MAX_CELLS);
        aspect = width / height;
        grid->cols = (size_t)min(sqrtf(target_cells * aspect) + 0.5f, (float)D2D_GRID_MAX_SIDE);
        grid->rows = (size_t)min(sqrtf(target_cells / aspect) + 0.5f, (float)D2D_GRID_MAX_SIDE);
        if (grid->cols < 1) grid->cols = 1;
        if (grid->rows < 1) grid->rows = 1;
        if (grid->cols * grid->rows > D2D_GRID_MAX_CELLS)
        {
            if (grid->cols > grid->rows)
                grid->cols = D2D_GRID_MAX_CELLS / grid->rows;
            else
                grid->rows = D2D_GRID_MAX_CELLS / grid->cols;
        }
    }

    grid->cell_w = width / (float)grid->cols;
    grid->cell_h = height / (float)grid->rows;
    grid->origin_x = total_bounds->left;
    grid->origin_y = total_bounds->top;

    grid_size = grid->cols * grid->rows;
    grid->cells = calloc(grid_size, sizeof(*grid->cells));
    if (!grid->cells)
        return FALSE;
    for (i = 0; i < grid_size; ++i)
        grid->cells[i] = SIZE_MAX;

    /* Allocate entry pool: each segment typically spans 1-4 cells.
     * We use 8x as generous upper bound and grow if needed. */
    grid->entry_capacity = segment_count * 8;
    if (grid->entry_capacity < 64)
        grid->entry_capacity = 64;
    grid->entries = calloc(grid->entry_capacity, sizeof(*grid->entries));
    if (!grid->entries)
    {
        free(grid->cells);
        grid->cells = NULL;
        return FALSE;
    }
    grid->entry_count = 0;

    return TRUE;
}

static size_t d2d_grid_clamp_cell(double f, size_t count)
{
    /* A slightly negative coordinate (float drift at the min edge) clamps to
     * cell 0, as does a NaN, which a range that overflows float produces;
     * anything at or past the far edge clamps to the last cell. Comparing
     * before the conversion keeps values a size_t cannot hold out of it. */
    if (!(f >= 0.0))
        return 0;
    if (f >= (double)count)
        return count - 1;
    return (size_t)f;
}

/* Map an AABB to the range of grid cells it covers. The mapping is monotonic
 * in each coordinate, so two boxes that overlap or touch share a cell. */
static void d2d_grid_get_cell_range(const struct d2d_grid *grid, const D2D_RECT_F *bounds,
        size_t *cx0, size_t *cy0, size_t *cx1, size_t *cy1)
{
    *cx0 = d2d_grid_clamp_cell((bounds->left   - grid->origin_x) / grid->cell_w, grid->cols);
    *cy0 = d2d_grid_clamp_cell((bounds->top    - grid->origin_y) / grid->cell_h, grid->rows);
    *cx1 = d2d_grid_clamp_cell((bounds->right  - grid->origin_x) / grid->cell_w, grid->cols);
    *cy1 = d2d_grid_clamp_cell((bounds->bottom - grid->origin_y) / grid->cell_h, grid->rows);
}

static BOOL d2d_grid_insert(struct d2d_grid *grid, size_t segment_idx,
        const D2D_RECT_F *bounds)
{
    size_t cx0, cy0, cx1, cy1, cx, cy, cell_idx;
    struct d2d_grid_entry *entry;

    d2d_grid_get_cell_range(grid, bounds, &cx0, &cy0, &cx1, &cy1);

    for (cy = cy0; cy <= cy1; ++cy)
    {
        for (cx = cx0; cx <= cx1; ++cx)
        {
            /* Grow entry pool if needed */
            if (grid->entry_count >= grid->entry_capacity)
            {
                size_t new_cap = grid->entry_capacity * 2;
                struct d2d_grid_entry *new_entries = realloc(grid->entries,
                        new_cap * sizeof(*new_entries));
                if (!new_entries)
                    return FALSE;
                grid->entries = new_entries;
                grid->entry_capacity = new_cap;
            }

            entry = &grid->entries[grid->entry_count];
            entry->segment_idx = segment_idx;
            cell_idx = cy * grid->cols + cx;
            entry->next = grid->cells[cell_idx];
            grid->cells[cell_idx] = grid->entry_count;
            ++grid->entry_count;
        }
    }

    return TRUE;
}

static void d2d_grid_destroy(struct d2d_grid *grid)
{
    free(grid->cells);
    free(grid->entries);
    memset(grid, 0, sizeof(*grid));
}

static BOOL d2d_segments_adjacent(const struct d2d_segment_desc *a,
        const struct d2d_segment_desc *b, const struct d2d_geometry *geometry)
{
    size_t diff, n;

    if (a->idx.figure_idx != b->idx.figure_idx)
        return FALSE;

    n = geometry->u.path.figures[a->idx.figure_idx].vertex_count;
    if (a->idx.vertex_idx > b->idx.vertex_idx)
        diff = a->idx.vertex_idx - b->idx.vertex_idx;
    else
        diff = b->idx.vertex_idx - a->idx.vertex_idx;

    return (diff == 1 || diff == n - 1);
}


static BOOL d2d_geometry_intersect_segment_descs(struct d2d_geometry *geometry,
        struct d2d_geometry_intersections *intersections, const struct d2d_segment_desc *desc_i,
        const struct d2d_segment_desc *desc_j)
{
    if (d2d_vertex_type_is_bezier(desc_j->type))
    {
        if (d2d_vertex_type_is_bezier(desc_i->type))
            return d2d_geometry_intersect_bezier_bezier(geometry, intersections,
                    &desc_i->idx, 0.0f, 1.0f, &desc_j->idx, 0.0f, 1.0f);
        return d2d_geometry_intersect_bezier_line(geometry, intersections, &desc_j->idx, &desc_i->idx);
    }
    if (d2d_vertex_type_is_bezier(desc_i->type))
        return d2d_geometry_intersect_bezier_line(geometry, intersections, &desc_i->idx, &desc_j->idx);
    return d2d_geometry_intersect_line_line(geometry, intersections, &desc_i->idx, &desc_j->idx);
}

/* Intersect the geometry's segments with themselves. For small segment
 * counts (< 16), use the straightforward O(n^2) approach. For larger
 * geometries, build a uniform spatial grid and only test segment pairs
 * that share at least one grid cell.
 *
 * The grid leaves out the pairs of adjacent segments and the pairs whose
 * bounds lie apart, which the loop for small geometries tests, and an
 * adjacent pair of curves can come out of that test with a crossing next to
 * the shared vertex. "part" asks for the pairs of the grid whatever the
 * size: the geometry is a group of figures of a path that goes by the grid
 * as a whole, see d2d_path_geometry_close_groups().
 *
 * Only the fill needs the crossings, and hollow figures are not part of it.
 * A filled figure that was cut where a hollow one crosses it got vertices
 * that Windows does not have, and its edges looked different there. */
static BOOL d2d_geometry_intersect_self(struct d2d_geometry *geometry, BOOL part)
{
    struct d2d_geometry_intersections intersections = {0};
    const struct d2d_figure *figure_p, *figure_q;
    struct d2d_segment_idx idx_p, idx_q;
    enum d2d_vertex_type type_p, type_q;
    BOOL ret = FALSE;
    size_t max_q;

    struct d2d_segment_desc *segment_descs = NULL;
    size_t segment_count = 0, segment_capacity = 0;
    struct d2d_grid grid = {0};
    D2D_RECT_F total_bounds;
    BOOL use_grid = FALSE;
    size_t *tested = NULL;

    if (!geometry->u.path.figure_count)
        return TRUE;

    /* --- Step 1: Count segments and decide whether to use grid --- */
    {
        size_t fi, vi;
        for (fi = 0; fi < geometry->u.path.figure_count; ++fi)
        {
            const struct d2d_figure *fig = &geometry->u.path.figures[fi];

            if (fig->flags & D2D_FIGURE_FLAG_HOLLOW)
                continue;
            for (vi = 0; vi < fig->vertex_count; ++vi)
            {
                if (fig->vertex_types[vi] != D2D_VERTEX_TYPE_END)
                    ++segment_capacity;
            }
        }
    }

    if (segment_capacity >= 16 || part)
    {
        /* --- Step 2: Build segment descriptors with per-segment AABBs --- */
        segment_descs = calloc(segment_capacity, sizeof(*segment_descs));
        if (segment_descs)
        {
            size_t fi, vi, ci;

            total_bounds.left = FLT_MAX;
            total_bounds.top = FLT_MAX;
            total_bounds.right = -FLT_MAX;
            total_bounds.bottom = -FLT_MAX;

            for (fi = 0; fi < geometry->u.path.figure_count; ++fi)
            {
                const struct d2d_figure *fig = &geometry->u.path.figures[fi];

                if (fig->flags & D2D_FIGURE_FLAG_HOLLOW)
                    continue;
                ci = 0;
                for (vi = 0; vi < fig->vertex_count; ++vi)
                {
                    enum d2d_vertex_type vtype = fig->vertex_types[vi];
                    if (vtype == D2D_VERTEX_TYPE_END)
                        continue;

                    if (segment_count < segment_capacity)
                    {
                        struct d2d_segment_desc *desc = &segment_descs[segment_count];
                        size_t next_vi = vi + 1;

                        desc->idx.figure_idx = fi;
                        desc->idx.vertex_idx = vi;
                        desc->idx.control_idx = ci;
                        desc->type = vtype;
                        desc->flat_idx = segment_count;

                        if (d2d_vertex_type_is_bezier(vtype))
                        {
                            d2d_rect_get_bezier_bounds(&desc->bounds,
                                    &fig->vertices[vi],
                                    &fig->bezier_controls[ci],
                                    &fig->vertices[next_vi]);
                        }
                        else
                        {
                            if (next_vi >= fig->vertex_count)
                                next_vi = 0;
                            d2d_segment_get_line_bounds(&desc->bounds,
                                    &fig->vertices[vi],
                                    &fig->vertices[next_vi]);
                        }

                        d2d_rect_union(&total_bounds, &desc->bounds);
                        ++segment_count;
                    }

                    if (d2d_vertex_type_is_bezier(vtype))
                        ++ci;
                }
            }

            /* --- Step 3: Build spatial grid --- */
            if (segment_count >= 16 && d2d_grid_init(&grid, &total_bounds, segment_count))
            {
                size_t si;
                use_grid = TRUE;
                for (si = 0; si < segment_count; ++si)
                {
                    if (!d2d_grid_insert(&grid, si, &segment_descs[si].bounds))
                    {
                        use_grid = FALSE;
                        break;
                    }
                }
            }

            /* Allocate tested-array for duplicate avoidance */
            if (use_grid)
            {
                tested = calloc(segment_count, sizeof(*tested));
                if (!tested)
                    use_grid = FALSE;
            }
        }
    }

    if (use_grid)
    {
        /* --- Grid-accelerated intersection loop --- */
        size_t i, j;

        for (i = 0; i < segment_count; ++i)
        {
            const struct d2d_segment_desc *desc_i = &segment_descs[i];
            size_t cx0, cy0, cx1, cy1, cx, cy;

            /* tested[j] holds the outer index that last tested j, plus one:
             * clearing a flag array for every outer segment instead wrote
             * segment_count bytes per segment, a gigabyte for 32,000 segments. */

            /* Compute grid cell range for segment i */
            cx0 = (size_t)((desc_i->bounds.left   - grid.origin_x) / grid.cell_w);
            cy0 = (size_t)((desc_i->bounds.top    - grid.origin_y) / grid.cell_h);
            cx1 = (size_t)((desc_i->bounds.right  - grid.origin_x) / grid.cell_w);
            cy1 = (size_t)((desc_i->bounds.bottom - grid.origin_y) / grid.cell_h);
            if (cx0 >= grid.cols) cx0 = grid.cols - 1;
            if (cy0 >= grid.rows) cy0 = grid.rows - 1;
            if (cx1 >= grid.cols) cx1 = grid.cols - 1;
            if (cy1 >= grid.rows) cy1 = grid.rows - 1;

            for (cy = cy0; cy <= cy1; ++cy)
            {
                for (cx = cx0; cx <= cx1; ++cx)
                {
                    size_t ei = grid.cells[cy * grid.cols + cx];

                    while (ei != SIZE_MAX)
                    {
                        const struct d2d_grid_entry *entry = &grid.entries[ei];
                        j = entry->segment_idx;
                        ei = entry->next;

                        /* Only test j < i to avoid duplicates (like original) */
                        if (j >= i)
                            continue;

                        /* Skip if already tested via another shared cell */
                        if (tested[j] == i + 1)
                            continue;
                        tested[j] = i + 1;

                        /* Skip adjacent segments (share a vertex — endpoint
                         * intersections are filtered by s/t strictly in (0,1)) */
                        if (d2d_segments_adjacent(desc_i, &segment_descs[j], geometry))
                            continue;

                        /* Fine-grained AABB overlap check */
                        if (!d2d_rect_check_overlap(&desc_i->bounds,
                                &segment_descs[j].bounds))
                            continue;

                        if (!d2d_geometry_intersect_segment_descs(geometry, &intersections,
                                desc_i, &segment_descs[j]))
                            goto done;
                    }
                }
            }
        }
    }
    else if (part && segment_descs)
    {
        /* The pairs the grid would test. */
        size_t i, j;

        for (i = 0; i < segment_count; ++i)
        {
            for (j = 0; j < i; ++j)
            {
                if (d2d_segments_adjacent(&segment_descs[i], &segment_descs[j], geometry))
                    continue;
                if (!d2d_rect_check_overlap(&segment_descs[i].bounds, &segment_descs[j].bounds))
                    continue;
                if (!d2d_geometry_intersect_segment_descs(geometry, &intersections,
                        &segment_descs[i], &segment_descs[j]))
                    goto done;
            }
        }
    }
    else
    {
        /* --- Original brute-force loop for small geometries --- */
        for (idx_p.figure_idx = 0; idx_p.figure_idx < geometry->u.path.figure_count;
                ++idx_p.figure_idx)
        {
            figure_p = &geometry->u.path.figures[idx_p.figure_idx];
            if (figure_p->flags & D2D_FIGURE_FLAG_HOLLOW)
                continue;
            idx_p.control_idx = 0;
            for (idx_p.vertex_idx = 0; idx_p.vertex_idx < figure_p->vertex_count;
                    ++idx_p.vertex_idx)
            {
                if ((type_p = figure_p->vertex_types[idx_p.vertex_idx]) == D2D_VERTEX_TYPE_END)
                    continue;

                for (idx_q.figure_idx = 0; idx_q.figure_idx <= idx_p.figure_idx;
                        ++idx_q.figure_idx)
                {
                    figure_q = &geometry->u.path.figures[idx_q.figure_idx];
                    if (figure_q->flags & D2D_FIGURE_FLAG_HOLLOW)
                        continue;
                    if (idx_q.figure_idx != idx_p.figure_idx)
                    {
                        if (!d2d_rect_check_overlap(&figure_p->bounds, &figure_q->bounds))
                            continue;
                        if ((max_q = figure_q->vertex_count)
                                && figure_q->vertex_types[max_q - 1] == D2D_VERTEX_TYPE_END)
                            --max_q;
                    }
                    else
                    {
                        max_q = idx_p.vertex_idx;
                    }

                    idx_q.control_idx = 0;
                    for (idx_q.vertex_idx = 0; idx_q.vertex_idx < max_q; ++idx_q.vertex_idx)
                    {
                        type_q = figure_q->vertex_types[idx_q.vertex_idx];
                        if (d2d_vertex_type_is_bezier(type_q))
                        {
                            if (d2d_vertex_type_is_bezier(type_p))
                            {
                                if (!d2d_geometry_intersect_bezier_bezier(geometry,
                                        &intersections, &idx_p, 0.0f, 1.0f,
                                        &idx_q, 0.0f, 1.0f))
                                    goto done;
                            }
                            else
                            {
                                if (!d2d_geometry_intersect_bezier_line(geometry,
                                        &intersections, &idx_q, &idx_p))
                                    goto done;
                            }
                            ++idx_q.control_idx;
                        }
                        else
                        {
                            if (d2d_vertex_type_is_bezier(type_p))
                            {
                                if (!d2d_geometry_intersect_bezier_line(geometry,
                                        &intersections, &idx_p, &idx_q))
                                    goto done;
                            }
                            else
                            {
                                if (!d2d_geometry_intersect_line_line(geometry,
                                        &intersections, &idx_p, &idx_q))
                                    goto done;
                            }
                        }
                    }
                }
                if (d2d_vertex_type_is_bezier(type_p))
                    ++idx_p.control_idx;
            }
        }
    }

    qsort(intersections.intersections, intersections.intersection_count,
            sizeof(*intersections.intersections), d2d_geometry_intersections_compare);
    ret = d2d_geometry_apply_intersections(geometry, &intersections);

done:
    free(tested);
    d2d_grid_destroy(&grid);
    free(segment_descs);
    free(intersections.intersections);
    return ret;
}

static HRESULT d2d_path_geometry_triangulate(struct d2d_geometry *geometry)
{
    struct d2d_cdt_edge_ref left_edge, right_edge;
    size_t vertex_count, i, j;
    struct d2d_cdt cdt = {0};
    D2D1_POINT_2F *vertices;
#ifdef __i386__
    unsigned int control_word_x87, mask = 0;
#endif

    for (i = 0, vertex_count = 0; i < geometry->u.path.figure_count; ++i)
    {
        if (geometry->u.path.figures[i].flags & D2D_FIGURE_FLAG_HOLLOW)
            continue;
        vertex_count += geometry->u.path.figures[i].vertex_count;
    }

    if (!vertex_count || (vertex_count < 3 && !geometry->fill.bezier_vertex_count))
    {
        WARN("Geometry has %lu vertices.\n", (long)vertex_count);
        return S_OK;
    }

    if (!(vertices = calloc(vertex_count, sizeof(*vertices))))
        return E_OUTOFMEMORY;

    for (i = 0, j = 0; i < geometry->u.path.figure_count; ++i)
    {
        if (geometry->u.path.figures[i].flags & D2D_FIGURE_FLAG_HOLLOW)
            continue;
        memcpy(&vertices[j], geometry->u.path.figures[i].vertices,
                geometry->u.path.figures[i].vertex_count * sizeof(*vertices));
        j += geometry->u.path.figures[i].vertex_count;
    }

    /* Sort vertices, eliminate duplicates. The vertices that stay move down
     * behind the last one kept; moving the rest of the array for every
     * duplicate was quadratic for a path of many figures that share points. */
    qsort(vertices, vertex_count, sizeof(*vertices), d2d_cdt_compare_vertices);
    for (i = 1, j = 1; i < vertex_count; ++i)
    {
        if (memcmp(&vertices[j - 1], &vertices[i], sizeof(*vertices)))
            vertices[j++] = vertices[i];
    }
    vertex_count = j;

    if (vertex_count < 3)
    {
        WARN("Geometry has %lu vertices after eliminating duplicates.\n", (long)vertex_count);
        /* A figure of two curves has two vertices and is filled by its curve
         * triangles alone. Their corners have to be found among the vertices
         * of the fill nevertheless: when the figure is a group of a larger
         * path, a missing corner made the antialiasing give up the seams
         * between curves and faces for the whole path. */
        if (geometry->fill.bezier_vertex_count)
        {
            geometry->fill.vertices = vertices;
            geometry->fill.vertex_count = vertex_count;
        }
        else
        {
            free(vertices);
        }
        return S_OK;
    }

    geometry->fill.vertices = vertices;
    geometry->fill.vertex_count = vertex_count;

    cdt.free_edge = ~0u;
    cdt.vertices = vertices;
    cdt.vertex_count = vertex_count;

#ifdef __i386__
    control_word_x87 = _controlfp(0, 0);
    _controlfp(_PC_24, mask = _MCW_PC);
#endif
    if (!d2d_cdt_triangulate(&cdt, 0, vertex_count, &left_edge, &right_edge))
        goto fail;
    if (!d2d_cdt_insert_segments(&cdt, geometry))
        goto fail;
#ifdef __i386__
    _controlfp(control_word_x87, _MCW_PC);
    mask = 0;
#endif

    if (!d2d_cdt_generate_faces(&cdt, geometry))
        goto fail;

    free(cdt.edges);
    return S_OK;

fail:
    geometry->fill.vertices = NULL;
    geometry->fill.vertex_count = 0;
    free(vertices);
    free(cdt.edges);
#ifdef __i386__
    if (mask) _controlfp(control_word_x87, mask);
#endif
    return E_FAIL;
}

static BOOL d2d_path_geometry_add_figure(struct d2d_geometry *geometry)
{
    struct d2d_figure *figure;

    if (!d2d_array_reserve((void **)&geometry->u.path.figures, &geometry->u.path.figures_size,
            geometry->u.path.figure_count + 1, sizeof(*geometry->u.path.figures)))
    {
        ERR("Failed to grow figures array.\n");
        return FALSE;
    }

    figure = &geometry->u.path.figures[geometry->u.path.figure_count];
    memset(figure, 0, sizeof(*figure));
    figure->bounds.left = FLT_MAX;
    figure->bounds.top = FLT_MAX;
    figure->bounds.right = -FLT_MAX;
    figure->bounds.bottom = -FLT_MAX;

    ++geometry->u.path.figure_count;
    return TRUE;
}

/* The four vertices of a join sit on the corner. "prev" and "next" are the unit
 * directions into and out of it; which corner of the join kite a vertex stands
 * for is encoded in the vector lengths, 1 or 2: inner point (1, 1), edge point
 * of prev (1, 2), edge point of next (2, 1), tip (2, 2). The outline vertex
 * shader builds the kite for the stroke's line join from that, so the join
 * type does not have to be known when the geometry is tessellated. A straight
 * continuation needs no join; a hairpin is left to the shader, which draws the
 * half disc of a round join there and nothing for the others. */
static BOOL d2d_geometry_outline_add_join(struct d2d_geometry *geometry,
        const D2D1_POINT_2F *prev, const D2D1_POINT_2F *p0, const D2D1_POINT_2F *next)
{
    struct d2d_outline_vertex *v;
    struct d2d_face *f;
    size_t base_idx;
    float dx, dy;

    /* prev points from p0 back to the previous vertex. */
    dx = -prev->x;
    dy = -prev->y;
    if (dx * next->x + dy * next->y > 0.9999f)
        return TRUE;

    if (!d2d_array_reserve((void **)&geometry->outline.vertices, &geometry->outline.vertices_size,
            geometry->outline.vertex_count + 4, sizeof(*geometry->outline.vertices)))
    {
        ERR("Failed to grow outline vertices array.\n");
        return FALSE;
    }
    base_idx = geometry->outline.vertex_count;
    v = &geometry->outline.vertices[base_idx];

    if (!d2d_array_reserve((void **)&geometry->outline.faces, &geometry->outline.faces_size,
            geometry->outline.face_count + 2, sizeof(*geometry->outline.faces)))
    {
        ERR("Failed to grow outline faces array.\n");
        return FALSE;
    }
    f = &geometry->outline.faces[geometry->outline.face_count];

    d2d_outline_vertex_set(&v[0], p0->x, p0->y, dx, dy, next->x, next->y);
    d2d_outline_vertex_set(&v[1], p0->x, p0->y, dx, dy, 2.0f * next->x, 2.0f * next->y);
    d2d_outline_vertex_set(&v[2], p0->x, p0->y, 2.0f * dx, 2.0f * dy, next->x, next->y);
    d2d_outline_vertex_set(&v[3], p0->x, p0->y, 2.0f * dx, 2.0f * dy, 2.0f * next->x, 2.0f * next->y);
    geometry->outline.vertex_count += 4;

    d2d_face_set(&f[0], base_idx + 2, base_idx + 3, base_idx + 0);
    d2d_face_set(&f[1], base_idx + 0, base_idx + 3, base_idx + 1);
    geometry->outline.face_count += 2;

    return TRUE;
}

/* The four vertices of a cap sit on the end point, "prev" is the outward
 * direction and "next" its opposite; the vector lengths encode the corner of
 * the cap quad as for a join, with the lengths 3 and 4 in place of 1 and 2 on
 * the next vector of a start cap and on the prev vector of an end cap, which
 * tells the outline vertex shader that it is a cap and which cap style to use.
 * The end of a dash that is not an end of the figure takes the dash cap; it
 * carries the lengths 5 and 6 instead. */
static void d2d_outline_cap_vertices_ex(struct d2d_outline_vertex *v, const D2D1_POINT_2F *p,
        float dx, float dy, BOOL start, BOOL dash)
{
    float c = dash ? 5.0f : 3.0f, a = start ? 1.0f : c, b = start ? c : 1.0f;

    d2d_outline_vertex_set(&v[0], p->x, p->y, a * dx, a * dy, -b * dx, -b * dy);
    d2d_outline_vertex_set(&v[1], p->x, p->y, a * dx, a * dy, -(b + 1.0f) * dx, -(b + 1.0f) * dy);
    d2d_outline_vertex_set(&v[2], p->x, p->y, (a + 1.0f) * dx, (a + 1.0f) * dy, -b * dx, -b * dy);
    d2d_outline_vertex_set(&v[3], p->x, p->y, (a + 1.0f) * dx, (a + 1.0f) * dy, -(b + 1.0f) * dx, -(b + 1.0f) * dy);
}

void d2d_outline_cap_vertices(struct d2d_outline_vertex *v, const D2D1_POINT_2F *p,
        float dx, float dy, BOOL start)
{
    d2d_outline_cap_vertices_ex(v, p, dx, dy, start, FALSE);
}

static BOOL d2d_geometry_outline_add_cap(struct d2d_geometry *geometry,
        const D2D1_POINT_2F *p, const D2D1_POINT_2F *outward, BOOL start, BOOL dash)
{
    struct d2d_face *f;
    size_t base_idx;

    if (!d2d_array_reserve((void **)&geometry->outline.vertices, &geometry->outline.vertices_size,
            geometry->outline.vertex_count + 4, sizeof(*geometry->outline.vertices)))
    {
        ERR("Failed to grow outline vertices array.\n");
        return FALSE;
    }
    base_idx = geometry->outline.vertex_count;

    if (!d2d_array_reserve((void **)&geometry->outline.faces, &geometry->outline.faces_size,
            geometry->outline.face_count + 2, sizeof(*geometry->outline.faces)))
    {
        ERR("Failed to grow outline faces array.\n");
        return FALSE;
    }
    f = &geometry->outline.faces[geometry->outline.face_count];

    d2d_outline_cap_vertices_ex(&geometry->outline.vertices[base_idx], p, outward->x, outward->y, start, dash);
    geometry->outline.vertex_count += 4;

    d2d_face_set(&f[0], base_idx + 2, base_idx + 3, base_idx + 0);
    d2d_face_set(&f[1], base_idx + 0, base_idx + 3, base_idx + 1);
    geometry->outline.face_count += 2;

    return TRUE;
}

/* The four vertices of a straight segment, two on each end point. "prev" is
 * the direction along the segment, scaled by 8 plus a role code, and "next"
 * is the far end point. The outline vertex shader widens the quad to the
 * stroke from that and, where an end meets a flat cap, lengthens it by the
 * antialiasing margin and has the pixel shader ramp the end like the sides.
 * Code bits: 1 the side, 2 the far end point, 4 and 8 what the start meets,
 * 16 and 32 what the end meets (enum d2d_outline_end). */
void d2d_outline_line_vertices(struct d2d_outline_vertex *v, const D2D1_POINT_2F *p0,
        const D2D1_POINT_2F *p1, enum d2d_outline_end start, enum d2d_outline_end end)
{
    float code = 8.0f + 4.0f * start + 16.0f * end;
    D2D1_POINT_2F q;

    d2d_point_subtract(&q, p1, p0);
    if (q.x != 0.0f || q.y != 0.0f)
        d2d_point_normalise(&q);
    else
        d2d_point_set(&q, 1.0f, 0.0f);

    d2d_outline_vertex_set(&v[0], p0->x, p0->y, code * q.x, code * q.y, p1->x, p1->y);
    d2d_outline_vertex_set(&v[1], p0->x, p0->y, (code + 1.0f) * q.x, (code + 1.0f) * q.y, p1->x, p1->y);
    d2d_outline_vertex_set(&v[2], p1->x, p1->y, (code + 2.0f) * q.x, (code + 2.0f) * q.y, p0->x, p0->y);
    d2d_outline_vertex_set(&v[3], p1->x, p1->y, (code + 3.0f) * q.x, (code + 3.0f) * q.y, p0->x, p0->y);
}

static BOOL d2d_geometry_outline_add_line_segment(struct d2d_geometry *geometry,
        const D2D1_POINT_2F *p0, const D2D1_POINT_2F *next,
        enum d2d_outline_end start, enum d2d_outline_end end)
{
    struct d2d_outline_vertex *v;
    struct d2d_face *f;
    size_t base_idx;

    if (!d2d_array_reserve((void **)&geometry->outline.vertices, &geometry->outline.vertices_size,
            geometry->outline.vertex_count + 4, sizeof(*geometry->outline.vertices)))
    {
        ERR("Failed to grow outline vertices array.\n");
        return FALSE;
    }
    base_idx = geometry->outline.vertex_count;
    v = &geometry->outline.vertices[base_idx];

    if (!d2d_array_reserve((void **)&geometry->outline.faces, &geometry->outline.faces_size,
            geometry->outline.face_count + 2, sizeof(*geometry->outline.faces)))
    {
        ERR("Failed to grow outline faces array.\n");
        return FALSE;
    }
    f = &geometry->outline.faces[geometry->outline.face_count];

    d2d_outline_line_vertices(v, p0, next, start, end);
    geometry->outline.vertex_count += 4;

    d2d_face_set(&f[0], base_idx + 0, base_idx + 1, base_idx + 2);
    d2d_face_set(&f[1], base_idx + 2, base_idx + 1, base_idx + 3);
    geometry->outline.face_count += 2;

    return TRUE;
}

/* The vertices carry what the ends of the piece meet in the length of "next":
 * 1 + what the start meets + 4 * what the end meets, plus 16 on the vertices
 * at p0 and 32 on those at p2, which the outline vertex shader lengthens by
 * the antialiasing margin where the end meets a flat cap. */
static BOOL d2d_geometry_outline_add_bezier_segment(struct d2d_geometry *geometry,
        const D2D1_POINT_2F *p0, const D2D1_POINT_2F *p1, const D2D1_POINT_2F *p2,
        enum d2d_outline_end start, enum d2d_outline_end end)
{
    float code = 1.0f + start + 4.0f * end, at_p0 = code + 16.0f, at_p2 = code + 32.0f;
    struct d2d_curve_outline_vertex *b;
    D2D1_POINT_2F r0, r1, r2;
    D2D1_POINT_2F q0, q1, q2;
    struct d2d_face *f;
    size_t base_idx;

    if (!d2d_array_reserve((void **)&geometry->outline.beziers, &geometry->outline.beziers_size,
            geometry->outline.bezier_count + 7, sizeof(*geometry->outline.beziers)))
    {
        ERR("Failed to grow outline beziers array.\n");
        return FALSE;
    }
    base_idx = geometry->outline.bezier_count;
    b = &geometry->outline.beziers[base_idx];

    if (!d2d_array_reserve((void **)&geometry->outline.bezier_faces, &geometry->outline.bezier_faces_size,
            geometry->outline.bezier_face_count + 5, sizeof(*geometry->outline.bezier_faces)))
    {
        ERR("Failed to grow outline faces array.\n");
        return FALSE;
    }
    f = &geometry->outline.bezier_faces[geometry->outline.bezier_face_count];

    d2d_point_lerp(&q0, p0, p1, 0.5f);
    d2d_point_lerp(&q1, p1, p2, 0.5f);
    d2d_point_lerp(&q2, &q0, &q1, 0.5f);

    d2d_point_subtract(&r0, &q0, p0);
    d2d_point_subtract(&r1, &q1, &q0);
    d2d_point_subtract(&r2, p2, &q1);

    d2d_point_normalise(&r0);
    d2d_point_normalise(&r1);
    d2d_point_normalise(&r2);

    if (d2d_point_ccw(p0, p1, p2) > 0.0f)
    {
        d2d_point_scale(&r0, -1.0f);
        d2d_point_scale(&r1, -1.0f);
        d2d_point_scale(&r2, -1.0f);
    }

    d2d_curve_outline_vertex_set(&b[0],  p0, p0, p1, p2,  r0.x,  r0.y,  at_p0 * r0.x,  at_p0 * r0.y);
    d2d_curve_outline_vertex_set(&b[1],  p0, p0, p1, p2, -r0.x, -r0.y, -at_p0 * r0.x, -at_p0 * r0.y);
    d2d_curve_outline_vertex_set(&b[2], &q0, p0, p1, p2,  r0.x,  r0.y,  code * r1.x,  code * r1.y);
    d2d_curve_outline_vertex_set(&b[3], &q2, p0, p1, p2, -r1.x, -r1.y, -code * r1.x, -code * r1.y);
    d2d_curve_outline_vertex_set(&b[4], &q1, p0, p1, p2,  r1.x,  r1.y,  code * r2.x,  code * r2.y);
    d2d_curve_outline_vertex_set(&b[5],  p2, p0, p1, p2, -r2.x, -r2.y, -at_p2 * r2.x, -at_p2 * r2.y);
    d2d_curve_outline_vertex_set(&b[6],  p2, p0, p1, p2,  r2.x,  r2.y,  at_p2 * r2.x,  at_p2 * r2.y);
    geometry->outline.bezier_count += 7;

    d2d_face_set(&f[0], base_idx + 0, base_idx + 1, base_idx + 2);
    d2d_face_set(&f[1], base_idx + 2, base_idx + 1, base_idx + 3);
    d2d_face_set(&f[2], base_idx + 3, base_idx + 4, base_idx + 2);
    d2d_face_set(&f[3], base_idx + 5, base_idx + 4, base_idx + 3);
    d2d_face_set(&f[4], base_idx + 5, base_idx + 6, base_idx + 4);
    geometry->outline.bezier_face_count += 5;

    return TRUE;
}

static BOOL d2d_geometry_outline_add_arc_quadrant(struct d2d_geometry *geometry,
        const D2D1_POINT_2F *p0, const D2D1_POINT_2F *p1, const D2D1_POINT_2F *p2)
{
    struct d2d_curve_outline_vertex *a;
    D2D1_POINT_2F r0, r1;
    struct d2d_face *f;
    size_t base_idx;

    if (!d2d_array_reserve((void **)&geometry->outline.arcs, &geometry->outline.arcs_size,
            geometry->outline.arc_count + 5, sizeof(*geometry->outline.arcs)))
    {
        ERR("Failed to grow outline arcs array.\n");
        return FALSE;
    }
    base_idx = geometry->outline.arc_count;
    a = &geometry->outline.arcs[base_idx];

    if (!d2d_array_reserve((void **)&geometry->outline.arc_faces, &geometry->outline.arc_faces_size,
            geometry->outline.arc_face_count + 3, sizeof(*geometry->outline.arc_faces)))
    {
        ERR("Failed to grow outline faces array.\n");
        return FALSE;
    }
    f = &geometry->outline.arc_faces[geometry->outline.arc_face_count];

    d2d_point_subtract(&r0, p1, p0);
    d2d_point_subtract(&r1, p2, p1);

    d2d_point_normalise(&r0);
    d2d_point_normalise(&r1);

    if (d2d_point_ccw(p0, p1, p2) > 0.0f)
    {
        d2d_point_scale(&r0, -1.0f);
        d2d_point_scale(&r1, -1.0f);
    }

    d2d_curve_outline_vertex_set(&a[0],  p0, p0, p1, p2,  r0.x,  r0.y,  r0.x,  r0.y);
    d2d_curve_outline_vertex_set(&a[1],  p0, p0, p1, p2, -r0.x, -r0.y, -r0.x, -r0.y);
    d2d_curve_outline_vertex_set(&a[2],  p1, p0, p1, p2,  r0.x,  r0.y,  r1.x,  r1.y);
    d2d_curve_outline_vertex_set(&a[3],  p2, p0, p1, p2, -r1.x, -r1.y, -r1.x, -r1.y);
    d2d_curve_outline_vertex_set(&a[4],  p2, p0, p1, p2,  r1.x,  r1.y,  r1.x,  r1.y);
    geometry->outline.arc_count += 5;

    d2d_face_set(&f[0], base_idx + 0, base_idx + 1, base_idx + 2);
    d2d_face_set(&f[1], base_idx + 2, base_idx + 1, base_idx + 3);
    d2d_face_set(&f[2], base_idx + 2, base_idx + 4, base_idx + 3);
    geometry->outline.arc_face_count += 3;

    return TRUE;
}

static BOOL d2d_geometry_add_figure_outline(struct d2d_geometry *geometry,
        struct d2d_figure *figure, D2D1_FIGURE_END figure_end)
{
    const D2D1_POINT_2F *prev, *p0, *p1, *next, *next_prev;
    enum d2d_outline_end start_end, end_end;
    size_t bezier_idx, i, vertex_count, last;
    enum d2d_vertex_type type;
    BOOL open;

    if (!(vertex_count = figure->vertex_count))
        return TRUE;

    p0 = &figure->vertices[0];
    if (figure_end == D2D1_FIGURE_END_CLOSED)
    {
        if (figure->vertex_types[vertex_count - 1] == D2D_VERTEX_TYPE_END && !--vertex_count)
            return TRUE;

        /* In case of a CLOSED path, a join between first and last vertex is
         * required. */
        if (d2d_vertex_type_is_bezier(figure->vertex_types[vertex_count - 1]))
            prev = &figure->bezier_controls[figure->bezier_control_count - 1];
        else
            prev = &figure->vertices[vertex_count - 1];
    }
    else
    {
        if (!--vertex_count)
            return TRUE;
        prev = p0;
    }

    /* The first and the last segment of an open figure end in the start and
     * the end cap. */
    open = figure_end != D2D1_FIGURE_END_CLOSED;
    last = vertex_count - 1;
    while (last && figure->vertex_types[last] == D2D_VERTEX_TYPE_NONE)
        --last;

    for (i = 0, bezier_idx = 0; i < vertex_count; ++i)
    {
        if ((type = figure->vertex_types[i]) == D2D_VERTEX_TYPE_NONE)
        {
            prev = next_prev = &figure->vertices[i];
            continue;
        }

        start_end = open && !i ? D2D_OUTLINE_END_START_CAP : D2D_OUTLINE_END_JOIN;
        end_end = open && i == last ? D2D_OUTLINE_END_END_CAP : D2D_OUTLINE_END_JOIN;

        /* next: tangent along next segment, at p0.
         * p1: next vertex. */
        if (d2d_vertex_type_is_bezier(type))
        {
            next_prev = next = &figure->bezier_controls[bezier_idx++];
            /* type BEZIER implies i + 1 < figure->vertex_count. */
            p1 = &figure->vertices[i + 1];

            if (!d2d_geometry_outline_add_bezier_segment(geometry, p0, next, p1, start_end, end_end))
            {
                ERR("Failed to add bezier segment.\n");
                return FALSE;
            }
        }
        else
        {
            if (i + 1 == figure->vertex_count)
                next = p1 = &figure->vertices[0];
            else
                next = p1 = &figure->vertices[i + 1];
            next_prev = p0;

            if (!d2d_geometry_outline_add_line_segment(geometry, p0, p1, start_end, end_end))
            {
                ERR("Failed to add line segment.\n");
                return FALSE;
            }
        }

        if (i || figure_end == D2D1_FIGURE_END_CLOSED)
        {
            D2D1_POINT_2F q_next, q_prev;

            d2d_point_subtract(&q_prev, prev, p0);
            d2d_point_subtract(&q_next, next, p0);

            d2d_point_normalise(&q_prev);
            d2d_point_normalise(&q_next);

            if (!d2d_geometry_outline_add_join(geometry, &q_prev, p0, &q_next))
            {
                ERR("Failed to add join.\n");
                return FALSE;
            }
        }
        else
        {
            D2D1_POINT_2F outward;

            /* The start cap of an open figure points away from the first segment. */
            d2d_point_subtract(&outward, p0, next);
            d2d_point_normalise(&outward);
            if (!d2d_geometry_outline_add_cap(geometry, p0, &outward, TRUE, FALSE))
            {
                ERR("Failed to add start cap.\n");
                return FALSE;
            }
        }

        p0 = p1;
        prev = next_prev;
    }

    if (figure_end != D2D1_FIGURE_END_CLOSED)
    {
        D2D1_POINT_2F outward;

        d2d_point_subtract(&outward, p0, prev);
        d2d_point_normalise(&outward);
        if (!d2d_geometry_outline_add_cap(geometry, p0, &outward, FALSE, FALSE))
        {
            ERR("Failed to add end cap.\n");
            return FALSE;
        }
    }

    return TRUE;
}

static BOOL d2d_geometry_fill_add_arc_triangle(struct d2d_geometry *geometry,
        const D2D1_POINT_2F *p0, const D2D1_POINT_2F *p1, const D2D1_POINT_2F *p2)
{
    struct d2d_curve_vertex *a;

    if (!d2d_array_reserve((void **)&geometry->fill.arc_vertices, &geometry->fill.arc_vertices_size,
            geometry->fill.arc_vertex_count + 3, sizeof(*geometry->fill.arc_vertices)))
        return FALSE;

    a = &geometry->fill.arc_vertices[geometry->fill.arc_vertex_count];
    d2d_curve_vertex_set(&a[0], p0, 0.0f, 1.0f, -1.0f);
    d2d_curve_vertex_set(&a[1], p1, 1.0f, 1.0f, -1.0f);
    d2d_curve_vertex_set(&a[2], p2, 1.0f, 0.0f, -1.0f);
    geometry->fill.arc_vertex_count += 3;

    return TRUE;
}

void d2d_geometry_cleanup(struct d2d_geometry *geometry)
{
    free(geometry->outline.arc_faces);
    free(geometry->outline.arcs);
    free(geometry->outline.bezier_faces);
    free(geometry->outline.beziers);
    free(geometry->outline.faces);
    free(geometry->outline.vertices);
    free(geometry->fill.arc_vertices);
    free(geometry->fill.bezier_vertices);
    free(geometry->fill.faces);
    free(geometry->fill.vertices);
    ID2D1Factory_Release(geometry->factory);
}

static void d2d_geometry_init(struct d2d_geometry *geometry, ID2D1Factory *factory,
        const D2D1_MATRIX_3X2_F *transform, const struct ID2D1GeometryVtbl *vtbl,
        const struct d2d_geometry_ops *ops)
{
    geometry->ID2D1Geometry_iface.lpVtbl = vtbl;
    geometry->refcount = 1;
    ID2D1Factory_AddRef(geometry->factory = factory);
    geometry->transform = *transform;
    geometry->ops = ops;
}

static inline struct d2d_geometry *impl_from_ID2D1GeometrySink(ID2D1GeometrySink *iface)
{
    return CONTAINING_RECORD(iface, struct d2d_geometry, u.path.ID2D1GeometrySink_iface);
}

static HRESULT STDMETHODCALLTYPE d2d_geometry_sink_QueryInterface(ID2D1GeometrySink *iface, REFIID iid, void **out)
{
    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (IsEqualGUID(iid, &IID_ID2D1GeometrySink)
            || IsEqualGUID(iid, &IID_ID2D1SimplifiedGeometrySink)
            || IsEqualGUID(iid, &IID_IUnknown))
    {
        ID2D1GeometrySink_AddRef(iface);
        *out = iface;
        return S_OK;
    }

    WARN("%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid(iid));

    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE d2d_geometry_sink_AddRef(ID2D1GeometrySink *iface)
{
    struct d2d_geometry *geometry = impl_from_ID2D1GeometrySink(iface);

    TRACE("iface %p.\n", iface);

    return ID2D1Geometry_AddRef(&geometry->ID2D1Geometry_iface);
}

static ULONG STDMETHODCALLTYPE d2d_geometry_sink_Release(ID2D1GeometrySink *iface)
{
    struct d2d_geometry *geometry = impl_from_ID2D1GeometrySink(iface);

    TRACE("iface %p.\n", iface);

    return ID2D1Geometry_Release(&geometry->ID2D1Geometry_iface);
}

static void STDMETHODCALLTYPE d2d_geometry_sink_SetFillMode(ID2D1GeometrySink *iface, D2D1_FILL_MODE mode)
{
    struct d2d_geometry *geometry = impl_from_ID2D1GeometrySink(iface);

    TRACE("iface %p, mode %#x.\n", iface, mode);

    if (geometry->u.path.state == D2D_GEOMETRY_STATE_CLOSED)
        return;
    geometry->u.path.fill_mode = mode;
}

static void d2d_geometry_set_error(struct d2d_geometry *geometry, HRESULT code)
{
    if (geometry->u.path.state == D2D_GEOMETRY_STATE_ERROR)
        return;

    geometry->u.path.state = D2D_GEOMETRY_STATE_ERROR;
    geometry->u.path.code = code;
}

static void STDMETHODCALLTYPE d2d_geometry_sink_SetSegmentFlags(ID2D1GeometrySink *iface, D2D1_PATH_SEGMENT flags)
{
    struct d2d_geometry *geometry = impl_from_ID2D1GeometrySink(iface);

    TRACE("iface %p, flags %#x.\n", iface, flags);

    if (flags & ~(D2D1_PATH_SEGMENT_FORCE_UNSTROKED | D2D1_PATH_SEGMENT_FORCE_ROUND_LINE_JOIN))
    {
        d2d_geometry_set_error(geometry, E_INVALIDARG);
        return;
    }

    if (flags != D2D1_PATH_SEGMENT_NONE)
        FIXME("Ignoring flags %#x.\n", flags);

    geometry->u.path.segment_flags = flags;
}

static void STDMETHODCALLTYPE d2d_geometry_sink_BeginFigure(ID2D1GeometrySink *iface,
        D2D1_POINT_2F start_point, D2D1_FIGURE_BEGIN figure_begin)
{
    struct d2d_geometry *geometry = impl_from_ID2D1GeometrySink(iface);
    struct d2d_figure *figure;

    TRACE("iface %p, start_point %s, figure_begin %#x.\n",
            iface, debug_d2d_point_2f(&start_point), figure_begin);

    if (geometry->u.path.state != D2D_GEOMETRY_STATE_OPEN)
    {
        d2d_geometry_set_error(geometry, D2DERR_WRONG_STATE);
        return;
    }

    if (!d2d_path_geometry_add_figure(geometry))
    {
        ERR("Failed to add figure.\n");
        d2d_geometry_set_error(geometry, E_OUTOFMEMORY);
        return;
    }

    figure = &geometry->u.path.figures[geometry->u.path.figure_count - 1];
    if (!d2d_figure_begin(figure, start_point, figure_begin))
    {
        d2d_geometry_set_error(geometry, E_OUTOFMEMORY);
        return;
    }

    geometry->u.path.state = D2D_GEOMETRY_STATE_FIGURE;
}

static void STDMETHODCALLTYPE d2d_geometry_sink_AddLines(ID2D1GeometrySink *iface,
        const D2D1_POINT_2F *points, UINT32 count)
{
    struct d2d_geometry *geometry = impl_from_ID2D1GeometrySink(iface);

    TRACE("iface %p, points %p, count %u.\n", iface, points, count);

    if (geometry->u.path.state != D2D_GEOMETRY_STATE_FIGURE)
    {
        d2d_geometry_set_error(geometry, D2DERR_WRONG_STATE);
        return;
    }

    if (!d2d_figure_add_line_segments(geometry, points, count))
    {
        d2d_geometry_set_error(geometry, E_OUTOFMEMORY);
        return;
    }

    geometry->u.path.segment_count += count;
}

static void STDMETHODCALLTYPE d2d_geometry_sink_AddBeziers(ID2D1GeometrySink *iface,
        const D2D1_BEZIER_SEGMENT *beziers, UINT32 count)
{
    struct d2d_geometry *geometry = impl_from_ID2D1GeometrySink(iface);

    TRACE("iface %p, beziers %p, count %u.\n", iface, beziers, count);

    if (geometry->u.path.state != D2D_GEOMETRY_STATE_FIGURE)
    {
        d2d_geometry_set_error(geometry, D2DERR_WRONG_STATE);
        return;
    }

    if (!d2d_figure_add_bezier_segments(geometry, beziers, count))
    {
        d2d_geometry_set_error(geometry, E_OUTOFMEMORY);
        return;
    }

    geometry->u.path.segment_count += count;
}

/* Large paths (wine-dev issue 572).
 *
 * Serum 2 draws the gradient area behind its oscillator view, zoomed in while
 * MIDI plays, as one filled path of up to 5 million vertices per frame, a few
 * hundred pixels of which are in view. Two things cost about a second per
 * frame: EndFigure() built the stroke outline of the figure (four vertices and
 * two faces per segment, 480 MB for that path), though the path is never
 * stroked, and Close() triangulated the whole path for the fill. Windows
 * tessellates a geometry when it is drawn, under the transform of that draw
 * and clipped to the target.
 *
 * A figure of D2D_LAZY_VERTEX_COUNT vertices or more without curves therefore
 * leaves EndFigure() without an outline, and the outline of the path, all of
 * its figures, is built when the path is first stroked
 * (d2d_geometry_acquire_outline()). A path of that many vertices without
 * curves leaves Close() without a fill; its first fill tessellates it, clipped
 * to the target of that fill mapped into geometry space with a margin for the
 * antialiasing ramps (d2d_device_context_get_fill_clip(),
 * d2d_geometry_acquire_fill()). A later fill that shows a part outside that
 * clip tessellates it again, a fill whose clip holds the whole path
 * tessellates the whole path once and keeps it. The clipped figures are
 * copies, so the figures of the path stay as the application built them, for
 * Stream(), FillContainsPoint() and the dashed strokes. Transformed and group
 * geometries copy the fill and the outline of the path they wrap when they are
 * created, empty for such a path, so every consumer goes through the acquire
 * functions, which find that path and hold a lock while the data is in use: a
 * second thread filling the same path under another transform would replace
 * it. WINE_D2D_LAZY_GEOMETRY=0 builds everything in EndFigure() and Close(),
 * as before. */
#define D2D_LAZY_VERTEX_COUNT 16384

static BOOL d2d_lazy_geometry_enabled(void)
{
    static int enabled = -1;
    char buf[8];

    if (enabled < 0)
        enabled = !(GetEnvironmentVariableA("WINE_D2D_LAZY_GEOMETRY", buf, sizeof(buf)) && !strcmp(buf, "0"));
    return enabled;
}

static void d2d_outline_free(struct d2d_outline *outline)
{
    free(outline->arc_faces);
    free(outline->arcs);
    free(outline->bezier_faces);
    free(outline->beziers);
    free(outline->faces);
    free(outline->vertices);
    memset(outline, 0, sizeof(*outline));
}

static void STDMETHODCALLTYPE d2d_geometry_sink_EndFigure(ID2D1GeometrySink *iface, D2D1_FIGURE_END figure_end)
{
    struct d2d_geometry *geometry = impl_from_ID2D1GeometrySink(iface);
    struct d2d_figure *figure;

    TRACE("iface %p, figure_end %#x.\n", iface, figure_end);

    if (geometry->u.path.state != D2D_GEOMETRY_STATE_FIGURE)
    {
        d2d_geometry_set_error(geometry, D2DERR_WRONG_STATE);
        return;
    }

    figure = &geometry->u.path.figures[geometry->u.path.figure_count - 1];
    if (!d2d_figure_end(figure, figure_end))
    {
        d2d_geometry_set_error(geometry, E_OUTOFMEMORY);
        return;
    }

    if (figure_end == D2D1_FIGURE_END_CLOSED)
        ++geometry->u.path.segment_count;

    /* The outline of a large figure is built when the path is first stroked
     * (comment above); the figures before it give theirs up, so that the
     * outline is built as one then. */
    if (geometry->u.path.lazy_outline.deferred || (figure->vertex_count >= D2D_LAZY_VERTEX_COUNT
            && !figure->bezier_control_count && d2d_lazy_geometry_enabled()))
    {
        if (!geometry->u.path.lazy_outline.deferred)
        {
            TRACE("Deferring the outline of path %p to its first stroke, figure of %Iu vertices.\n",
                    geometry, figure->vertex_count);
            d2d_outline_free(&geometry->outline);
            geometry->u.path.lazy_outline.deferred = TRUE;
        }
    }
    else if (!d2d_geometry_add_figure_outline(geometry, figure, figure_end))
    {
        ERR("Failed to add figure outline.\n");
        d2d_geometry_set_error(geometry, E_OUTOFMEMORY);
        return;
    }

    geometry->u.path.state = D2D_GEOMETRY_STATE_OPEN;
}

static void d2d_path_geometry_free_figures(struct d2d_geometry *geometry)
{
    size_t i;

    if (!geometry->u.path.figures)
        return;

    for (i = 0; i < geometry->u.path.figure_count; ++i)
        d2d_figure_cleanup(&geometry->u.path.figures[i]);

    free(geometry->u.path.figures);
    geometry->u.path.figures = NULL;
    geometry->u.path.figures_size = 0;
}

static BOOL d2d_geometry_get_bezier_segment_idx(struct d2d_geometry *geometry, struct d2d_segment_idx *idx, BOOL next)
{
    if (next)
    {
        ++idx->vertex_idx;
        ++idx->control_idx;
    }

    for (; idx->figure_idx < geometry->u.path.figure_count; ++idx->figure_idx, idx->vertex_idx = idx->control_idx = 0)
    {
        struct d2d_figure *figure = &geometry->u.path.figures[idx->figure_idx];

        if (!figure->bezier_control_count || figure->flags & D2D_FIGURE_FLAG_HOLLOW)
            continue;

        for (; idx->vertex_idx < figure->vertex_count; ++idx->vertex_idx)
        {
            if (d2d_vertex_type_is_bezier(figure->vertex_types[idx->vertex_idx]))
                return TRUE;
        }
    }

    return FALSE;
}

static BOOL d2d_geometry_get_first_bezier_segment_idx(struct d2d_geometry *geometry, struct d2d_segment_idx *idx)
{
    memset(idx, 0, sizeof(*idx));

    return d2d_geometry_get_bezier_segment_idx(geometry, idx, FALSE);
}

static BOOL d2d_geometry_get_next_bezier_segment_idx(struct d2d_geometry *geometry, struct d2d_segment_idx *idx)
{
    return d2d_geometry_get_bezier_segment_idx(geometry, idx, TRUE);
}

static BOOL d2d_geometry_check_bezier_overlap(struct d2d_geometry *geometry,
        const struct d2d_segment_idx *idx_p, const struct d2d_segment_idx *idx_q)
{
    const D2D1_POINT_2F *a[3], *b[3], *p[2], *q;
    const struct d2d_figure *figure;
    D2D1_POINT_2F v_q[3], v_p, v_qp;
    unsigned int i, j, score;
    float ccw_a, ccw_b, eps;
    float det, t;

    figure = &geometry->u.path.figures[idx_p->figure_idx];
    a[0] = &figure->vertices[idx_p->vertex_idx];
    a[1] = &figure->bezier_controls[idx_p->control_idx];
    a[2] = &figure->vertices[idx_p->vertex_idx + 1];

    figure = &geometry->u.path.figures[idx_q->figure_idx];
    b[0] = &figure->vertices[idx_q->vertex_idx];
    b[1] = &figure->bezier_controls[idx_q->control_idx];
    b[2] = &figure->vertices[idx_q->vertex_idx + 1];

    /* Two control triangles whose bounding boxes lie strictly apart share no
     * point, so neither the edge crossings nor the containment tests below
     * can find one. The caller leaves out the pairs that are apart when it
     * collects them, with the same comparison (d2d_bezier_pieces_apart());
     * this test catches the pairs that come apart as their triangles are
     * split. Boxes that touch keep the full test, as does a non-finite
     * coordinate, for which no comparison here holds. */
    if (max(a[0]->x, max(a[1]->x, a[2]->x)) < min(b[0]->x, min(b[1]->x, b[2]->x))
            || max(b[0]->x, max(b[1]->x, b[2]->x)) < min(a[0]->x, min(a[1]->x, a[2]->x))
            || max(a[0]->y, max(a[1]->y, a[2]->y)) < min(b[0]->y, min(b[1]->y, b[2]->y))
            || max(b[0]->y, max(b[1]->y, b[2]->y)) < min(a[0]->y, min(a[1]->y, a[2]->y)))
        return FALSE;

    /* Degenerate control triangles can't overlap in a way that splitting them
     * would resolve.  Note that a non-finite area needs to be rejected here as
     * well: every comparison against a NaN is false, so none of the tests below
     * would ever reject an overlap, and the caller would keep subdividing the
     * curve indefinitely. */
    ccw_a = d2d_point_ccw(a[0], a[1], a[2]);
    ccw_b = d2d_point_ccw(b[0], b[1], b[2]);
    if (!isfinite(ccw_a) || ccw_a == 0.0f || !isfinite(ccw_b) || ccw_b == 0.0f)
        return FALSE;

    /* Coincident segments have the same control triangle. Splitting one of
     * them would only produce two smaller triangles that still coincide with
     * the other's halves, and because the two curves would be split in a
     * different order they would end up with different vertices along the
     * same curve, leaving slivers between them. Keep them identical instead;
     * their curve triangles then cancel or add exactly. */
    if (d2d_bezier_segments_coincide(a, b))
        return FALSE;

    /* Two triangles no larger than the tolerance of d2d_point_tolerance() stay
     * as they are: what overlaps there is below that tolerance, and the
     * pieces of curves that cross or run along each other would otherwise
     * all be split on to the depth limit. */
    eps = d2d_point_tolerance(a[0]);
    if (d2d_bezier_segment_extent(a) <= eps && d2d_bezier_segment_extent(b) <= eps)
        return FALSE;

    d2d_point_subtract(&v_q[0], b[1], b[0]);
    d2d_point_subtract(&v_q[1], b[2], b[0]);
    d2d_point_subtract(&v_q[2], b[1], b[2]);

    /* Check for intersections between the edges. Strictly speaking we'd only
     * need to check 8 of the 9 possible intersections, since if there's any
     * intersection there has to be a second intersection as well. */
    for (i = 0; i < 3; ++i)
    {
        d2d_point_subtract(&v_p, a[(i & 1) + 1], a[i & 2]);
        for (j = 0; j < 3; ++j)
        {
            det = v_p.x * v_q[j].y - v_p.y * v_q[j].x;
            if (det == 0.0f)
                continue;

            d2d_point_subtract(&v_qp, a[i & 2], b[j & 2]);
            t = (v_q[j].x * v_qp.y - v_q[j].y * v_qp.x) / det;
            if (t <= 0.0f || t >= 1.0f)
                continue;

            t = (v_p.x * v_qp.y - v_p.y * v_qp.x) / det;
            if (t <= 0.0f || t >= 1.0f)
                continue;

            return TRUE;
        }
    }

    /* Check if one triangle is contained within the other. */
    for (j = 0, score = 0, q = a[1], p[0] = b[2]; j < 3; ++j)
    {
        p[1] = b[j];
        d2d_point_subtract(&v_p, p[1], p[0]);
        d2d_point_subtract(&v_qp, q, p[0]);

        if ((q->y < p[0]->y) != (q->y < p[1]->y) && v_qp.x < v_p.x * (v_qp.y / v_p.y))
            ++score;

        p[0] = p[1];
    }

    if (score & 1)
        return TRUE;

    for (j = 0, score = 0, q = b[1], p[0] = a[2]; j < 3; ++j)
    {
        p[1] = a[j];
        d2d_point_subtract(&v_p, p[1], p[0]);
        d2d_point_subtract(&v_qp, q, p[0]);

        if ((q->y < p[0]->y) != (q->y < p[1]->y) && v_qp.x < v_p.x * (v_qp.y / v_p.y))
            ++score;

        p[0] = p[1];
    }

    return score & 1;
}

static float d2d_geometry_bezier_ccw(struct d2d_geometry *geometry, const struct d2d_segment_idx *idx)
{
    const struct d2d_figure *figure = &geometry->u.path.figures[idx->figure_idx];
    size_t next = idx->vertex_idx + 1;

    return d2d_point_ccw(&figure->vertices[idx->vertex_idx],
            &figure->bezier_controls[idx->control_idx], &figure->vertices[next]);
}

/* Splitting a segment keeps its first half in place, and the overlap loop
 * tests that half again. Once the control triangle is only a few ULPs across,
 * the midpoints round back onto the existing coordinates and the first half
 * comes out identical to the segment, while the second half is a single
 * point. Such a split changes nothing, and the overlap test keeps reporting
 * the same overlap because the area of the triangle is tiny but not zero.
 * Only that exact case counts: a split that merely moves the midpoint onto an
 * end point still changes the control point and may resolve the overlap a few
 * splits later, and stopping there leaves an overlap the triangulation then
 * has to cope with. */
static BOOL d2d_geometry_bezier_split_progresses(const struct d2d_geometry *geometry,
        const struct d2d_segment_idx *idx)
{
    const struct d2d_figure *figure = &geometry->u.path.figures[idx->figure_idx];
    const D2D1_POINT_2F *p[3];
    D2D1_POINT_2F q[3];

    p[0] = &figure->vertices[idx->vertex_idx];
    p[1] = &figure->bezier_controls[idx->control_idx];
    p[2] = &figure->vertices[idx->vertex_idx + 1];

    d2d_point_lerp(&q[0], p[0], p[1], 0.5f);
    d2d_point_lerp(&q[1], p[1], p[2], 0.5f);
    d2d_point_lerp(&q[2], &q[0], &q[1], 0.5f);

    return q[0].x != p[1]->x || q[0].y != p[1]->y || q[2].x != p[2]->x || q[2].y != p[2]->y;
}

static BOOL d2d_geometry_split_bezier(struct d2d_geometry *geometry, const struct d2d_segment_idx *idx)
{
    const D2D1_POINT_2F *p[3];
    struct d2d_figure *figure;
    D2D1_POINT_2F q[3];
    size_t next;

    figure = &geometry->u.path.figures[idx->figure_idx];
    p[0] = &figure->vertices[idx->vertex_idx];
    p[1] = &figure->bezier_controls[idx->control_idx];
    next = idx->vertex_idx + 1;
    p[2] = &figure->vertices[next];

    d2d_point_lerp(&q[0], p[0], p[1], 0.5f);
    d2d_point_lerp(&q[1], p[1], p[2], 0.5f);
    d2d_point_lerp(&q[2], &q[0], &q[1], 0.5f);

    figure->bezier_controls[idx->control_idx] = q[0];
    if (!(d2d_figure_insert_bezier_controls(figure, idx->control_idx + 1, 1, &q[1])))
        return FALSE;
    if (!(d2d_figure_insert_vertex(figure, idx->vertex_idx + 1, q[2])))
        return FALSE;
    figure->vertex_types[idx->vertex_idx + 1] = D2D_VERTEX_TYPE_SPLIT_BEZIER;

    return TRUE;
}

struct d2d_bezier_cap
{
    D2D1_POINT_2F p[3];     /* Canonical: p[0] is the lesser end point. */
    size_t ordinal;         /* Position in the bezier segment iteration order. */
    size_t group;
    BOOL reversed;
};

static int d2d_bezier_cap_compare(const void *a, const void *b)
{
    const struct d2d_bezier_cap *ca = a, *cb = b;

    if (ca->p[0].x < cb->p[0].x)
        return -1;
    if (ca->p[0].x > cb->p[0].x)
        return 1;
    /* Coincidence is a matter of tolerance and not transitive, so which
     * segments form a group depends on the order they are looked at in.
     * Segments with the same x are common (the two ends of a symmetric
     * shape), and qsort() left their order to chance. */
    return ca->ordinal < cb->ordinal ? -1 : ca->ordinal > cb->ordinal;
}

/* Coincident curve segments of different figures keep the same control
 * triangle (d2d_geometry_check_bezier_overlap() refuses to split them), so
 * their curve triangles would be rasterised on top of each other. The fill
 * rule says how many of them count: two arcs running the same way fill their
 * side once, an arc and its reverse cancel out, and under the alternate rule
 * every pair cancels. Emit a single curve triangle for a group with a
 * non-zero net winding and none otherwise. The chords stay in their figures
 * and are handled by the triangulation like any other edge, so the polygon
 * part of the fill is already correct. */
static BOOL d2d_geometry_shared_bezier_caps(struct d2d_geometry *geometry, BOOL **emit, size_t *emitted)
{
    struct d2d_bezier_cap *caps, *ca, *cb;
    struct d2d_segment_idx idx;
    const D2D1_POINT_2F *p[3];
    struct d2d_figure *figure;
    size_t count, i, j, next;
    BOOL *e;

    *emit = NULL;
    *emitted = 0;
    if (!d2d_geometry_get_first_bezier_segment_idx(geometry, &idx))
        return TRUE;
    count = 1;
    while (d2d_geometry_get_next_bezier_segment_idx(geometry, &idx))
        ++count;
    *emitted = count;
    if (count < 2)
        return TRUE;

    if (!(caps = calloc(count, sizeof(*caps))))
        return FALSE;
    d2d_geometry_get_first_bezier_segment_idx(geometry, &idx);
    for (i = 0; i < count; ++i, d2d_geometry_get_next_bezier_segment_idx(geometry, &idx))
    {
        figure = &geometry->u.path.figures[idx.figure_idx];
        p[0] = &figure->vertices[idx.vertex_idx];
        p[1] = &figure->bezier_controls[idx.control_idx];
        if ((next = idx.vertex_idx + 1) == figure->vertex_count)
            next = 0;
        p[2] = &figure->vertices[next];

        ca = &caps[i];
        ca->ordinal = i;
        ca->group = i;
        ca->reversed = p[2]->x < p[0]->x || (p[2]->x == p[0]->x && p[2]->y < p[0]->y);
        ca->p[0] = ca->reversed ? *p[2] : *p[0];
        ca->p[1] = *p[1];
        ca->p[2] = ca->reversed ? *p[0] : *p[2];
    }
    qsort(caps, count, sizeof(*caps), d2d_bezier_cap_compare);

    /* Sorted by the lesser end point's x, so coincident segments sit next to
     * each other, at most a tolerance apart. */
    for (i = 0; i < count; ++i)
    {
        const D2D1_POINT_2F *pa[3], *pb[3];

        ca = &caps[i];
        if (ca->group != ca->ordinal)
            continue;
        pa[0] = &ca->p[0]; pa[1] = &ca->p[1]; pa[2] = &ca->p[2];
        for (j = i + 1; j < count; ++j)
        {
            cb = &caps[j];
            if (cb->p[0].x - ca->p[0].x > d2d_point_tolerance(&ca->p[0]))
                break;
            if (cb->group != cb->ordinal)
                continue;
            pb[0] = &cb->p[0]; pb[1] = &cb->p[1]; pb[2] = &cb->p[2];
            if (d2d_bezier_segments_coincide(pa, pb))
                cb->group = ca->ordinal;
        }
    }

    if (!(e = malloc(count * sizeof(*e))))
    {
        free(caps);
        return FALSE;
    }
    for (i = 0; i < count; ++i)
        e[i] = TRUE;

    for (i = 0; i < count; ++i)
    {
        int net = 0;
        size_t n = 0;

        ca = &caps[i];
        if (ca->group != ca->ordinal)
            continue;
        /* The members of a group were found within the tolerance above. */
        for (j = i; j < count; ++j)
        {
            cb = &caps[j];
            if (cb->p[0].x - ca->p[0].x > d2d_point_tolerance(&ca->p[0]))
                break;
            if (cb->group != ca->ordinal)
                continue;
            net += cb->reversed == ca->reversed ? 1 : -1;
            ++n;
            if (j != i)
                e[cb->ordinal] = FALSE;
        }
        if (n < 2)
            continue;
        if (geometry->u.path.fill_mode == D2D1_FILL_MODE_ALTERNATE ? !(n & 1) : !net)
            e[ca->ordinal] = FALSE;
        TRACE("%Iu coincident bezier segments, net winding %d.\n", n, net);
    }

    *emitted = 0;
    for (i = 0; i < count; ++i)
        if (e[i])
            ++*emitted;
    *emit = e;
    free(caps);
    return TRUE;
}

/* Whether the control point of a quadratic piece lies on its chord to within 1e-4
 * of the chord's length. */
static BOOL d2d_quadratic_is_degenerate(const D2D1_POINT_2F *p0, const D2D1_POINT_2F *c, const D2D1_POINT_2F *p2)
{
    float ex = p2->x - p0->x, ey = p2->y - p0->y, l2 = ex * ex + ey * ey;
    float cross = (c->x - p0->x) * ey - (c->y - p0->y) * ex;

    return cross * cross <= 1e-8f * l2 * l2;
}

/* Splitting a pair of overlapping control triangles separates them only if
 * the curves themselves do not cross. Where they do cross, or run along each
 * other, the halves keep overlapping at every level, and without a bound the
 * loop below only stops once a triangle has rounded down to a point: at a
 * depth of about 25 for coordinates in the hundreds. Every split adds a
 * segment that is tested against all earlier ones and shifts the figure
 * arrays behind it, so that tail is what makes a path with many crossings
 * take seconds, and a cluster of nodes at nearly the same coordinates grow
 * past a million vertices without finishing (WineHQ bug 60265). Stop at a
 * depth where a piece covers 1/256 of its curve. The pair then keeps an
 * overlap no larger than that piece's control triangle, the same state the
 * loop reaches through rounding, only sooner. */
#define D2D_BEZIER_MAX_SPLIT_DEPTH 8

/* Ceiling on the number of Bézier segments a path may grow to while
 * splitting, as a multiple of the count it started with. The depth bound
 * alone still allows every segment to become 256, which a path of a few
 * thousand near-coincident curves would turn into memory exhaustion. */
#define D2D_BEZIER_MAX_SEGMENT_FACTOR 16
#define D2D_BEZIER_MIN_SEGMENT_BUDGET 4096

/* A Bézier segment of the overlap pass. The pieces form a list in the order
 * in which d2d_geometry_get_next_bezier_segment_idx() visits the segments. A
 * split leaves the first half at the segment's position and links the second
 * half right after it. */
struct d2d_bezier_piece
{
    struct d2d_segment_idx idx;     /* Kept in step with the figure arrays. */
    D2D_RECT_F bounds;              /* Of the control triangle. */
    size_t next;                    /* SIZE_MAX at the end of the list. */
    size_t stamp;                   /* The last query that collected the piece. */
    unsigned char depth;            /* Subdivision depth. */
    BOOL unbounded;                 /* Has a coordinate that is not finite. */
};

struct d2d_bezier_candidate
{
    size_t figure_idx;
    size_t vertex_idx;
    size_t piece;
};

/* Below this number of pieces the list is walked instead of a grid built. */
#define D2D_BEZIER_GRID_MIN_PIECES 32
/* Grid entries allowed per piece before the cells are made larger. */
#define D2D_BEZIER_GRID_MAX_COVER 16

struct d2d_bezier_pieces
{
    struct d2d_bezier_piece *pieces;
    size_t size;
    size_t count;

    BOOL use_grid;
    struct d2d_grid grid;           /* The pieces with finite coordinates. */
    size_t *unbounded;              /* The others. */
    size_t unbounded_size;
    size_t unbounded_count;

    struct d2d_bezier_candidate *candidates;
    size_t candidates_size;
    size_t candidate_count;
    size_t query;
};

static void d2d_bezier_pieces_cleanup(struct d2d_bezier_pieces *pieces)
{
    if (pieces->use_grid)
        d2d_grid_destroy(&pieces->grid);
    free(pieces->unbounded);
    free(pieces->candidates);
    free(pieces->pieces);
}

/* The bounds are computed exactly as d2d_geometry_check_bezier_overlap()
 * computes them, so that d2d_bezier_pieces_apart() rejects the pairs that
 * function rejects by its bounding box test, and no others. */
static void d2d_bezier_piece_update(const struct d2d_geometry *geometry, struct d2d_bezier_piece *piece)
{
    const struct d2d_figure *figure = &geometry->u.path.figures[piece->idx.figure_idx];
    const D2D1_POINT_2F *a[3];

    a[0] = &figure->vertices[piece->idx.vertex_idx];
    a[1] = &figure->bezier_controls[piece->idx.control_idx];
    a[2] = &figure->vertices[piece->idx.vertex_idx + 1];

    piece->bounds.left = min(a[0]->x, min(a[1]->x, a[2]->x));
    piece->bounds.right = max(a[0]->x, max(a[1]->x, a[2]->x));
    piece->bounds.top = min(a[0]->y, min(a[1]->y, a[2]->y));
    piece->bounds.bottom = max(a[0]->y, max(a[1]->y, a[2]->y));
    piece->unbounded = !isfinite(a[0]->x) || !isfinite(a[0]->y) || !isfinite(a[1]->x)
            || !isfinite(a[1]->y) || !isfinite(a[2]->x) || !isfinite(a[2]->y);
}

static BOOL d2d_bezier_pieces_apart(const struct d2d_bezier_piece *a, const struct d2d_bezier_piece *b)
{
    return a->bounds.right < b->bounds.left || b->bounds.right < a->bounds.left
            || a->bounds.bottom < b->bounds.top || b->bounds.bottom < a->bounds.top;
}

static BOOL d2d_bezier_piece_precedes(const struct d2d_bezier_piece *a, const struct d2d_bezier_piece *b)
{
    if (a->idx.figure_idx != b->idx.figure_idx)
        return a->idx.figure_idx < b->idx.figure_idx;
    return a->idx.vertex_idx < b->idx.vertex_idx;
}

static BOOL d2d_bezier_pieces_register(struct d2d_bezier_pieces *pieces, size_t idx)
{
    const struct d2d_bezier_piece *piece = &pieces->pieces[idx];

    if (!pieces->use_grid)
        return TRUE;

    if (!piece->unbounded)
        return d2d_grid_insert(&pieces->grid, idx, &piece->bounds);

    if (!d2d_array_reserve((void **)&pieces->unbounded, &pieces->unbounded_size,
            pieces->unbounded_count + 1, sizeof(*pieces->unbounded)))
        return FALSE;
    pieces->unbounded[pieces->unbounded_count++] = idx;

    return TRUE;
}

static BOOL d2d_bezier_pieces_init(struct d2d_bezier_pieces *pieces, struct d2d_geometry *geometry, size_t count)
{
    size_t i, bounded = 0, covered, cx0, cy0, cx1, cy1;
    struct d2d_bezier_piece *piece;
    struct d2d_segment_idx idx;
    D2D_RECT_F total = {0};

    memset(pieces, 0, sizeof(*pieces));
    if (!(pieces->pieces = calloc(count, sizeof(*pieces->pieces))))
        return FALSE;
    pieces->size = pieces->count = count;

    d2d_geometry_get_first_bezier_segment_idx(geometry, &idx);
    for (i = 0; i < count; ++i)
    {
        piece = &pieces->pieces[i];
        piece->idx = idx;
        piece->next = i + 1 < count ? i + 1 : SIZE_MAX;
        d2d_bezier_piece_update(geometry, piece);
        if (!piece->unbounded)
        {
            if (!bounded++)
                total = piece->bounds;
            else
            {
                total.left = min(total.left, piece->bounds.left);
                total.top = min(total.top, piece->bounds.top);
                total.right = max(total.right, piece->bounds.right);
                total.bottom = max(total.bottom, piece->bounds.bottom);
            }
        }
        d2d_geometry_get_next_bezier_segment_idx(geometry, &idx);
    }

    if (bounded < D2D_BEZIER_GRID_MIN_PIECES || !d2d_grid_init(&pieces->grid, &total, bounded))
        return TRUE;
    pieces->use_grid = TRUE;

    /* A control triangle is entered into every cell its bounds cover. With
     * many large triangles on top of each other that is the number of pieces
     * times the number of cells; enlarge the cells until the entries are a
     * small multiple of the pieces, down to a single cell, which tests every
     * pair again. */
    for (;;)
    {
        for (i = 0, covered = 0; i < count; ++i)
        {
            if (pieces->pieces[i].unbounded)
                continue;
            d2d_grid_get_cell_range(&pieces->grid, &pieces->pieces[i].bounds, &cx0, &cy0, &cx1, &cy1);
            covered += (cx1 - cx0 + 1) * (cy1 - cy0 + 1);
        }
        if (covered <= bounded * D2D_BEZIER_GRID_MAX_COVER || (pieces->grid.cols == 1 && pieces->grid.rows == 1))
            break;
        cx0 = max(pieces->grid.cols / 2, 1);
        cy0 = max(pieces->grid.rows / 2, 1);
        pieces->grid.cell_w *= (float)pieces->grid.cols / (float)cx0;
        pieces->grid.cell_h *= (float)pieces->grid.rows / (float)cy0;
        pieces->grid.cols = cx0;
        pieces->grid.rows = cy0;
    }

    for (i = 0; i < count; ++i)
    {
        if (!d2d_bezier_pieces_register(pieces, i))
            return FALSE;
    }

    return TRUE;
}

static BOOL d2d_bezier_pieces_add_candidate(struct d2d_bezier_pieces *pieces, size_t idx)
{
    struct d2d_bezier_candidate *candidate;

    if (!d2d_array_reserve((void **)&pieces->candidates, &pieces->candidates_size,
            pieces->candidate_count + 1, sizeof(*pieces->candidates)))
        return FALSE;

    candidate = &pieces->candidates[pieces->candidate_count++];
    candidate->figure_idx = pieces->pieces[idx].idx.figure_idx;
    candidate->vertex_idx = pieces->pieces[idx].idx.vertex_idx;
    candidate->piece = idx;

    return TRUE;
}

static int d2d_bezier_candidate_compare(const void *a, const void *b)
{
    const struct d2d_bezier_candidate *ca = a, *cb = b;

    if (ca->figure_idx != cb->figure_idx)
        return ca->figure_idx < cb->figure_idx ? -1 : 1;
    if (ca->vertex_idx != cb->vertex_idx)
        return ca->vertex_idx < cb->vertex_idx ? -1 : 1;
    return 0;
}

/* Collect the pieces before piece p whose bounds are not apart from those of
 * p, in list order. */
static BOOL d2d_bezier_pieces_collect(struct d2d_bezier_pieces *pieces, size_t p)
{
    const struct d2d_bezier_piece *piece_p = &pieces->pieces[p], *piece_q;
    size_t cx0, cy0, cx1, cy1, cx, cy, i, q;

    pieces->candidate_count = 0;

    /* A coordinate that is not finite fails every comparison, so such a
     * piece is apart from none. */
    if (!pieces->use_grid || piece_p->unbounded)
    {
        for (q = 0; q != p; q = pieces->pieces[q].next)
        {
            if (!d2d_bezier_pieces_apart(piece_p, &pieces->pieces[q])
                    && !d2d_bezier_pieces_add_candidate(pieces, q))
                return FALSE;
        }
        return TRUE;
    }

    ++pieces->query;
    d2d_grid_get_cell_range(&pieces->grid, &piece_p->bounds, &cx0, &cy0, &cx1, &cy1);
    for (cy = cy0; cy <= cy1; ++cy)
    {
        for (cx = cx0; cx <= cx1; ++cx)
        {
            for (i = pieces->grid.cells[cy * pieces->grid.cols + cx]; i != SIZE_MAX; i = pieces->grid.entries[i].next)
            {
                q = pieces->grid.entries[i].segment_idx;
                piece_q = &pieces->pieces[q];
                if (piece_q->stamp == pieces->query)
                    continue;
                pieces->pieces[q].stamp = pieces->query;
                if (d2d_bezier_piece_precedes(piece_q, piece_p) && !d2d_bezier_pieces_apart(piece_p, piece_q)
                        && !d2d_bezier_pieces_add_candidate(pieces, q))
                    return FALSE;
            }
        }
    }
    for (i = 0; i < pieces->unbounded_count; ++i)
    {
        q = pieces->unbounded[i];
        piece_q = &pieces->pieces[q];
        if (d2d_bezier_piece_precedes(piece_q, piece_p) && !d2d_bezier_pieces_apart(piece_p, piece_q)
                && !d2d_bezier_pieces_add_candidate(pieces, q))
            return FALSE;
    }

    qsort(pieces->candidates, pieces->candidate_count, sizeof(*pieces->candidates), d2d_bezier_candidate_compare);

    return TRUE;
}

static BOOL d2d_bezier_pieces_split(struct d2d_bezier_pieces *pieces, struct d2d_geometry *geometry, size_t idx)
{
    struct d2d_bezier_piece *piece, *half;
    size_t i, half_idx;

    if (!d2d_array_reserve((void **)&pieces->pieces, &pieces->size, pieces->count + 1, sizeof(*pieces->pieces)))
    {
        ERR("Failed to grow Bézier piece array.\n");
        return FALSE;
    }

    piece = &pieces->pieces[idx];
    if (!d2d_geometry_split_bezier(geometry, &piece->idx))
        return FALSE;

    half_idx = pieces->count++;
    half = &pieces->pieces[half_idx];
    half->idx.figure_idx = piece->idx.figure_idx;
    half->idx.vertex_idx = piece->idx.vertex_idx + 1;
    half->idx.control_idx = piece->idx.control_idx + 1;
    half->stamp = 0;
    half->depth = ++piece->depth;
    half->next = piece->next;
    piece->next = half_idx;

    /* The split inserted a vertex and a control point into the figure. */
    for (i = half->next; i != SIZE_MAX && pieces->pieces[i].idx.figure_idx == piece->idx.figure_idx;
            i = pieces->pieces[i].next)
    {
        ++pieces->pieces[i].idx.vertex_idx;
        ++pieces->pieces[i].idx.control_idx;
    }

    d2d_bezier_piece_update(geometry, piece);
    d2d_bezier_piece_update(geometry, half);

    return d2d_bezier_pieces_register(pieces, half_idx);
}

/* Splitting curves at straight edges.
 *
 * A curve is filled by its control triangle and the triangulation by the
 * other two sides of that triangle or by its chord, depending on the side the
 * control point lies on. Both assume that nothing else of the outline passes
 * through the triangle. An edge that crosses the curve was found before and
 * ends in a vertex on it now, but one that runs through the triangle beside
 * the curve was not: a curve that bulges into the shape next to such an edge
 * was filled up to its chord (wine-dev issue 843). Split the curve until the
 * triangles of its pieces are clear of the edges. An edge that ends on the
 * curve leaves them once the chord of the last piece is close enough to the
 * tangent. WINE_D2D_CURVE_EDGES=0 leaves this out. */
struct d2d_straight_edge
{
    D2D1_POINT_2F p0, p1;
};

static BOOL d2d_curve_edges_enabled(void)
{
    static int enabled = -1;
    char buf[8];

    if (enabled < 0)
        enabled = !(GetEnvironmentVariableA("WINE_D2D_CURVE_EDGES", buf, sizeof(buf)) && !strcmp(buf, "0"));
    return enabled;
}

/* The straight edges of the filled figures, copied because splitting a curve
 * moves the vertices behind it. */
static BOOL d2d_geometry_get_straight_edges(const struct d2d_geometry *geometry,
        struct d2d_straight_edge **edges, size_t *count)
{
    size_t i, j, n = 0;

    *edges = NULL;
    *count = 0;
    for (i = 0; i < geometry->u.path.figure_count; ++i)
    {
        const struct d2d_figure *figure = &geometry->u.path.figures[i];

        if (!(figure->flags & D2D_FIGURE_FLAG_HOLLOW))
            n += figure->vertex_count;
    }
    if (!(*edges = malloc(max(n, 1) * sizeof(**edges))))
        return FALSE;
    for (i = 0; i < geometry->u.path.figure_count; ++i)
    {
        const struct d2d_figure *figure = &geometry->u.path.figures[i];

        if (figure->flags & D2D_FIGURE_FLAG_HOLLOW)
            continue;
        for (j = 0; j < figure->vertex_count; ++j)
        {
            const D2D1_POINT_2F *p0 = &figure->vertices[j];
            const D2D1_POINT_2F *p1 = &figure->vertices[j + 1 < figure->vertex_count ? j + 1 : 0];

            if (d2d_vertex_type_is_bezier(figure->vertex_types[j]) || !memcmp(p0, p1, sizeof(*p0)))
                continue;
            (*edges)[*count].p0 = *p0;
            (*edges)[(*count)++].p1 = *p1;
        }
    }
    return TRUE;
}

/* Whether the edge enters the control triangle of the piece, by more than the
 * rounding of the coordinates and by more than a thousandth of the height of
 * the triangle. */
static BOOL d2d_bezier_piece_meets_edge(const struct d2d_geometry *geometry, const struct d2d_bezier_piece *piece,
        const struct d2d_straight_edge *edge)
{
    const struct d2d_figure *figure = &geometry->u.path.figures[piece->idx.figure_idx];
    double area, longest = 0.0, lo = 0.0, hi = 1.0, extent, tolerance, length[3], d0, d1;
    const D2D1_POINT_2F *a[3];
    unsigned int i;

    if (max(edge->p0.x, edge->p1.x) < piece->bounds.left || min(edge->p0.x, edge->p1.x) > piece->bounds.right
            || max(edge->p0.y, edge->p1.y) < piece->bounds.top || min(edge->p0.y, edge->p1.y) > piece->bounds.bottom)
        return FALSE;

    a[0] = &figure->vertices[piece->idx.vertex_idx];
    a[1] = &figure->bezier_controls[piece->idx.control_idx];
    a[2] = &figure->vertices[piece->idx.vertex_idx + 1];

    area = ((double)a[1]->x - a[0]->x) * ((double)a[2]->y - a[0]->y)
            - ((double)a[1]->y - a[0]->y) * ((double)a[2]->x - a[0]->x);
    for (i = 0; i < 3; ++i)
    {
        const D2D1_POINT_2F *b = a[i], *c = a[(i + 1) % 3];

        length[i] = sqrt(((double)c->x - b->x) * ((double)c->x - b->x) + ((double)c->y - b->y) * ((double)c->y - b->y));
        longest = max(longest, length[i]);
    }
    /* Also for an area that is not a number. */
    if (!(fabs(area) > 0.0) || !isfinite(area) || !(length[0] > 0.0) || !(length[1] > 0.0) || !(length[2] > 0.0))
        return FALSE;
    extent = max(max(fabsf(piece->bounds.left), fabsf(piece->bounds.right)),
            max(fabsf(piece->bounds.top), fabsf(piece->bounds.bottom)));
    tolerance = max(4.0 * FLT_EPSILON * extent, 1e-3 * fabs(area) / longest);

    /* Clip the edge to the points further inside than the tolerance. */
    for (i = 0; i < 3; ++i)
    {
        const D2D1_POINT_2F *b = a[i], *c = a[(i + 1) % 3];
        double nx = -((double)c->y - b->y) / length[i], ny = ((double)c->x - b->x) / length[i];

        if (area < 0.0)
        {
            nx = -nx;
            ny = -ny;
        }
        d0 = nx * ((double)edge->p0.x - b->x) + ny * ((double)edge->p0.y - b->y) - tolerance;
        d1 = nx * ((double)edge->p1.x - b->x) + ny * ((double)edge->p1.y - b->y) - tolerance;
        if (!(d0 > 0.0) && !(d1 > 0.0))
            return FALSE;
        if (!(d0 > 0.0))
            lo = max(lo, d0 / (d0 - d1));
        else if (!(d1 > 0.0))
            hi = min(hi, d0 / (d0 - d1));
    }
    return lo < hi;
}

/* Split the piece, and the halves that come of it, until the edge does not
 * enter their control triangles. */
static BOOL d2d_bezier_pieces_split_at_edge(struct d2d_bezier_pieces *pieces, struct d2d_geometry *geometry,
        size_t p, const struct d2d_straight_edge *edge, size_t budget)
{
    size_t q, stop = pieces->pieces[p].next;

    for (q = p; q != stop; q = pieces->pieces[q].next)
    {
        while (d2d_bezier_piece_meets_edge(geometry, &pieces->pieces[q], edge))
        {
            if (pieces->pieces[q].depth >= D2D_BEZIER_MAX_SPLIT_DEPTH || pieces->count >= budget
                    || !d2d_geometry_bezier_split_progresses(geometry, &pieces->pieces[q].idx))
                break;
            if (!d2d_bezier_pieces_split(pieces, geometry, q))
                return FALSE;
        }
    }
    return TRUE;
}

/* The grid cells of a row the edge passes through, with one more on either
 * side against rounding. */
static void d2d_grid_get_edge_columns(const struct d2d_grid *grid, const struct d2d_straight_edge *edge,
        size_t row, size_t *cx0, size_t *cx1)
{
    float top = grid->origin_y + (float)row * grid->cell_h, bottom = top + grid->cell_h;
    float dy = edge->p1.y - edge->p0.y, t0 = 0.0f, t1 = 1.0f, x0, x1;

    if (dy != 0.0f)
    {
        t0 = (top - edge->p0.y) / dy;
        t1 = (bottom - edge->p0.y) / dy;
        if (t0 > t1)
        {
            x0 = t0;
            t0 = t1;
            t1 = x0;
        }
        t0 = min(max(t0, 0.0f), 1.0f);
        t1 = min(max(t1, 0.0f), 1.0f);
    }
    x0 = edge->p0.x + t0 * (edge->p1.x - edge->p0.x);
    x1 = edge->p0.x + t1 * (edge->p1.x - edge->p0.x);
    x0 = (min(x0, x1) - grid->origin_x) / grid->cell_w - 1.0f;
    x1 = (max(edge->p0.x + t0 * (edge->p1.x - edge->p0.x), x1) - grid->origin_x) / grid->cell_w + 1.0f;
    *cx0 = x0 > 0.0f ? min((size_t)min(x0, (float)grid->cols), grid->cols - 1) : 0;
    *cx1 = x1 > 0.0f ? min((size_t)min(x1, (float)grid->cols), grid->cols - 1) : 0;
}

static BOOL d2d_bezier_pieces_split_at_edges(struct d2d_bezier_pieces *pieces, struct d2d_geometry *geometry,
        size_t budget)
{
    size_t edge_count, e, p, i, cx, cx0, cx1, cy, cy0, cy1;
    struct d2d_straight_edge *edges;
    BOOL ret = FALSE;

    if (!d2d_geometry_get_straight_edges(geometry, &edges, &edge_count))
        return FALSE;

    for (e = 0; e < edge_count; ++e)
    {
        const struct d2d_straight_edge *edge = &edges[e];
        D2D_RECT_F bounds;

        if (!isfinite(edge->p0.x) || !isfinite(edge->p0.y) || !isfinite(edge->p1.x) || !isfinite(edge->p1.y))
            continue;

        if (!pieces->use_grid)
        {
            /* The halves of a split follow their piece, and find the edge gone. */
            for (p = 0; p != SIZE_MAX; p = pieces->pieces[p].next)
            {
                if (!pieces->pieces[p].unbounded
                        && !d2d_bezier_pieces_split_at_edge(pieces, geometry, p, edge, budget))
                    goto done;
            }
            continue;
        }

        d2d_segment_get_line_bounds(&bounds, &edge->p0, &edge->p1);
        d2d_grid_get_cell_range(&pieces->grid, &bounds, &cx0, &cy0, &cx1, &cy1);
        ++pieces->query;
        for (cy = cy0; cy <= cy1; ++cy)
        {
            d2d_grid_get_edge_columns(&pieces->grid, edge, cy, &cx0, &cx1);
            for (cx = cx0; cx <= cx1; ++cx)
            {
                /* A split enters its second half before the entries walked here. */
                for (i = pieces->grid.cells[cy * pieces->grid.cols + cx]; i != SIZE_MAX;
                        i = pieces->grid.entries[i].next)
                {
                    p = pieces->grid.entries[i].segment_idx;
                    if (pieces->pieces[p].stamp == pieces->query)
                        continue;
                    pieces->pieces[p].stamp = pieces->query;
                    if (!d2d_bezier_pieces_split_at_edge(pieces, geometry, p, edge, budget))
                        goto done;
                }
            }
        }
    }
    ret = TRUE;

done:
    free(edges);
    return ret;
}

/* Split overlapping Bézier control triangles.
 *
 * Every piece is tested against the pieces before it, in order, and the
 * larger triangle of an overlapping pair is split until the pair no longer
 * overlaps. d2d_geometry_check_bezier_overlap() finds no overlap between two
 * triangles whose bounds are apart, and both halves of a split lie within
 * the triangle that was split, so a pair that is apart stays apart whatever
 * is split later. Such pairs are left out here: a grid over the bounds
 * yields the earlier pieces that share a cell with a piece, which are then
 * visited in the order the full pass over all pairs would visit them. The
 * splits are those of the full pass; what is saved are the tests, which for
 * a path of many small figures were nearly all between pieces far apart: for
 * a path of 3,400 pieces, the corners of 320 rounded rectangles next to each
 * other, the pass over 5.7 million pairs took about 40 ms, and takes under
 * 2 ms for the pairs that share a cell. */
static HRESULT d2d_geometry_split_bezier_overlaps(struct d2d_geometry *geometry, size_t initial)
{
    struct d2d_bezier_pieces pieces;
    size_t budget, i, p, q, stop;
    BOOL split_q;

    if (!d2d_bezier_pieces_init(&pieces, geometry, initial))
        goto oom;
    budget = max(initial * D2D_BEZIER_MAX_SEGMENT_FACTOR, D2D_BEZIER_MIN_SEGMENT_BUDGET);

    /* The pieces only get smaller below, so they stay clear of the edges. */
    if (d2d_curve_edges_enabled() && !d2d_bezier_pieces_split_at_edges(&pieces, geometry, budget))
        goto oom;

    for (p = pieces.pieces[0].next; p != SIZE_MAX; p = pieces.pieces[p].next)
    {
        if (!d2d_bezier_pieces_collect(&pieces, p))
            goto oom;

        for (i = 0; i < pieces.candidate_count; ++i)
        {
            /* The halves split off a piece follow it in the list and are
             * tested against p as well, up to the piece that followed it
             * before. */
            q = pieces.candidates[i].piece;
            stop = pieces.pieces[q].next;
            do
            {
                while (d2d_geometry_check_bezier_overlap(geometry, &pieces.pieces[p].idx, &pieces.pieces[q].idx))
                {
                    split_q = fabsf(d2d_geometry_bezier_ccw(geometry, &pieces.pieces[q].idx))
                            > fabsf(d2d_geometry_bezier_ccw(geometry, &pieces.pieces[p].idx));

                    if (pieces.pieces[p].depth >= D2D_BEZIER_MAX_SPLIT_DEPTH
                            || pieces.pieces[q].depth >= D2D_BEZIER_MAX_SPLIT_DEPTH)
                        break;
                    if (pieces.count >= budget)
                    {
                        WARN("Bézier segment budget of %Iu exhausted, leaving control triangles overlapping.\n", budget);
                        break;
                    }

                    /* Split the other segment if the larger one cannot be split
                     * any further, and leave the pair alone if neither can: the
                     * loop would otherwise insert the same point forever, growing
                     * the figure until memory runs out. */
                    if (!d2d_geometry_bezier_split_progresses(geometry, &pieces.pieces[split_q ? q : p].idx))
                    {
                        split_q = !split_q;
                        if (!d2d_geometry_bezier_split_progresses(geometry, &pieces.pieces[split_q ? q : p].idx))
                            break;
                    }

                    if (!d2d_bezier_pieces_split(&pieces, geometry, split_q ? q : p))
                        goto oom;
                }
                q = pieces.pieces[q].next;
            } while (q != stop);
        }
    }

    if (TRACE_ON(d2d))
    {
        unsigned int max_depth = 0;

        for (i = 0; i < pieces.count; ++i)
            max_depth = max(max_depth, pieces.pieces[i].depth);
        TRACE("Split %Iu Bézier segments into %Iu, maximum depth %u.\n", initial, pieces.count, max_depth);
    }
    d2d_bezier_pieces_cleanup(&pieces);
    return S_OK;

oom:
    ERR("Failed to allocate memory for the Bézier pieces.\n");
    d2d_bezier_pieces_cleanup(&pieces);
    return E_OUTOFMEMORY;
}

static HRESULT d2d_geometry_resolve_beziers(struct d2d_geometry *geometry)
{
    size_t bezier_idx, i, ordinal, emitted, initial;
    struct d2d_figure_index index = {0};
    struct d2d_segment_idx idx_p;
    struct d2d_curve_vertex *b;
    const D2D1_POINT_2F *p[3];
    struct d2d_figure *figure;
    BOOL *emit;
    HRESULT hr;

    if (!d2d_geometry_get_first_bezier_segment_idx(geometry, &idx_p))
        return S_OK;

    initial = 1;
    while (d2d_geometry_get_next_bezier_segment_idx(geometry, &idx_p))
        ++initial;

    if (FAILED(hr = d2d_geometry_split_bezier_overlaps(geometry, initial)))
        return hr;

    if (!d2d_geometry_shared_bezier_caps(geometry, &emit, &emitted))
        return E_OUTOFMEMORY;
    geometry->fill.bezier_vertex_count = 3 * emitted;

    if (emitted && !(geometry->fill.bezier_vertices = calloc(geometry->fill.bezier_vertex_count,
            sizeof(*geometry->fill.bezier_vertices))))
    {
        ERR("Failed to allocate bezier vertices array.\n");
        geometry->fill.bezier_vertex_count = 0;
        free(emit);
        return E_OUTOFMEMORY;
    }

    bezier_idx = 0;
    ordinal = 0;
    if (d2d_geometry_get_first_bezier_segment_idx(geometry, &idx_p)) do
    {
        float sign = -1.0f;

        if (emit && !emit[ordinal++])
            continue;

        figure = &geometry->u.path.figures[idx_p.figure_idx];
        p[0] = &figure->vertices[idx_p.vertex_idx];
        p[1] = &figure->bezier_controls[idx_p.control_idx];

        /* A piece whose control point lies on its chord, as on a straight edge
         * that was added as a Bézier, encloses nothing worth a curve triangle:
         * at the threshold a chord of 1000 px is 0.05 px off the curve. Fill
         * along the chord instead. Inserting the control point into the outline,
         * as for one inside the filled area, would put three collinear points on
         * it, and the triangulation makes a triangle of no area there that leaves
         * the outline beside it without antialiasing. */
        i = idx_p.vertex_idx + 1;
        if (d2d_quadratic_is_degenerate(p[0], p[1], &figure->vertices[i == figure->vertex_count ? 0 : i]))
            continue;
        if (d2d_figure_index_point_inside(&index, geometry, p[1], FALSE))
        {
            D2D1_RECT_F bounds = figure->bounds;

            sign = 1.0f;
            d2d_figure_insert_vertex(figure, i, *p[1]);
            /* The index holds the bounds of the figures. */
            if (memcmp(&bounds, &figure->bounds, sizeof(bounds)))
                index.valid = FALSE;
            /* Inserting a vertex potentially invalidates p[0]. */
            p[0] = &figure->vertices[idx_p.vertex_idx];
            ++i;
        }

        if (i == figure->vertex_count)
            i = 0;
        p[2] = &figure->vertices[i];

        b = &geometry->fill.bezier_vertices[bezier_idx++ * 3];
        d2d_curve_vertex_set(&b[0], p[0], 0.0f, 0.0f, sign);
        d2d_curve_vertex_set(&b[1], p[1], 0.5f, 0.0f, sign);
        d2d_curve_vertex_set(&b[2], p[2], 1.0f, 1.0f, sign);
    } while (d2d_geometry_get_next_bezier_segment_idx(geometry, &idx_p));

    geometry->fill.bezier_vertex_count = bezier_idx * 3;
    free(emit);
    free(index.entries);
    return S_OK;
}


/* Cache of closed path tessellations, keyed by the figure data.
 *
 * Native Direct2D keeps the glyph tessellation per font and size; JUCE 8
 * applications that draw their text as path outlines (Cymatics Hotline, and
 * every JUCE 8 renderer that does not take the glyph run route) rebuild the
 * same geometries every frame: Hotline's editor closes 27 paths per frame
 * with about 1000 quadratic Béziers between them, and only 37 distinct paths
 * recur over hundreds of frames. Closing a path means resolving self
 * intersections and overlapping control triangles and a constrained Delaunay
 * triangulation, about 0.2 ms per glyph path; that was 40 % of the main
 * thread. Identical input produces identical output, so the result of
 * Close() is kept by its input and copied back on the next identical path.
 * The key is the fill mode and every figure's flags, vertices, vertex types
 * and control points, compared bit for bit; the value is the figure state
 * after Close() (intersections and split pieces are inserted into the
 * figures) and the fill arrays. Entries are evicted least recently used
 * when the cache exceeds its size; WINE_D2D_FILL_CACHE=0 disables it. */

#define D2D_FILL_CACHE_BUCKETS 256
#define D2D_FILL_CACHE_MAX_ENTRY_SIZE (256 * 1024)
#define D2D_FILL_CACHE_MAX_SIZE (8 * 1024 * 1024)

struct d2d_fill_cache_entry
{
    struct list lru_entry;
    struct list bucket_entry;
    uint32_t hash;
    size_t key_size;
    size_t value_size;
    uint8_t *data;
};

struct d2d_blob
{
    uint8_t *data;
    size_t size;
    size_t capacity;
    BOOL failed;
};

static CRITICAL_SECTION d2d_fill_cache_cs;
static CRITICAL_SECTION_DEBUG d2d_fill_cache_cs_debug =
{
    0, 0, &d2d_fill_cache_cs,
    { &d2d_fill_cache_cs_debug.ProcessLocksList, &d2d_fill_cache_cs_debug.ProcessLocksList },
      0, 0, { (DWORD_PTR)(__FILE__ ": d2d_fill_cache_cs") }
};
static CRITICAL_SECTION d2d_fill_cache_cs = { &d2d_fill_cache_cs_debug, -1, 0, 0, 0, 0 };

static struct
{
    struct list lru;
    struct list buckets[D2D_FILL_CACHE_BUCKETS];
    size_t size;
    BOOL initialised;
} d2d_fill_cache;

static BOOL d2d_fill_cache_enabled(void)
{
    static int enabled = -1;
    char buf[8];

    if (enabled < 0)
        enabled = !(GetEnvironmentVariableA("WINE_D2D_FILL_CACHE", buf, sizeof(buf)) && !strcmp(buf, "0"));
    return enabled;
}

static void d2d_blob_write(struct d2d_blob *blob, const void *data, size_t size)
{
    if (blob->failed || !size)
        return;
    if (!d2d_array_reserve((void **)&blob->data, &blob->capacity, blob->size + size, 1))
    {
        blob->failed = TRUE;
        return;
    }
    memcpy(blob->data + blob->size, data, size);
    blob->size += size;
}

#define d2d_blob_write_value(blob, v) d2d_blob_write(blob, &(v), sizeof(v))

static void d2d_blob_read(const uint8_t **p, void *dst, size_t size)
{
    memcpy(dst, *p, size);
    *p += size;
}

#define d2d_blob_read_value(p, v) d2d_blob_read(p, &(v), sizeof(v))

/* Replaces *array with a copy of count elements from the blob; count 0 leaves
 * NULL. Returns FALSE on allocation failure. */
static BOOL d2d_blob_read_array(const uint8_t **p, void **array, size_t *capacity, size_t count, size_t size)
{
    void *copy = NULL;

    if (count && !(copy = malloc(count * size)))
        return FALSE;
    if (count)
        memcpy(copy, *p, count * size);
    *p += count * size;
    free(*array);
    *array = copy;
    *capacity = count;
    return TRUE;
}

static uint32_t d2d_fill_cache_hash(const uint8_t *data, size_t size)
{
    uint32_t h = 2166136261u, w;
    size_t i;

    for (i = 0; i + sizeof(w) <= size; i += sizeof(w))
    {
        memcpy(&w, data + i, sizeof(w));
        h ^= w;
        h *= 0x9e3779b1u;
        h ^= h >> 15;
    }
    for (; i < size; ++i)
        h = (h ^ data[i]) * 16777619u;
    return h;
}

static void d2d_path_geometry_fill_cache_key(const struct d2d_geometry *geometry, struct d2d_blob *key)
{
    uint32_t fill_mode = geometry->u.path.fill_mode;
    size_t i;

    d2d_blob_write_value(key, fill_mode);
    d2d_blob_write_value(key, geometry->u.path.figure_count);
    for (i = 0; i < geometry->u.path.figure_count; ++i)
    {
        const struct d2d_figure *figure = &geometry->u.path.figures[i];

        d2d_blob_write_value(key, figure->flags);
        d2d_blob_write_value(key, figure->vertex_count);
        d2d_blob_write_value(key, figure->bezier_control_count);
        d2d_blob_write(key, figure->vertices, figure->vertex_count * sizeof(*figure->vertices));
        d2d_blob_write(key, figure->vertex_types, figure->vertex_count * sizeof(*figure->vertex_types));
        d2d_blob_write(key, figure->bezier_controls, figure->bezier_control_count * sizeof(*figure->bezier_controls));
    }
}

static void d2d_path_geometry_fill_cache_value(const struct d2d_geometry *geometry, struct d2d_blob *value)
{
    size_t i;

    for (i = 0; i < geometry->u.path.figure_count; ++i)
    {
        const struct d2d_figure *figure = &geometry->u.path.figures[i];

        d2d_blob_write_value(value, figure->flags);
        d2d_blob_write_value(value, figure->bounds);
        d2d_blob_write_value(value, figure->vertex_count);
        d2d_blob_write_value(value, figure->bezier_control_count);
        d2d_blob_write(value, figure->vertices, figure->vertex_count * sizeof(*figure->vertices));
        d2d_blob_write(value, figure->vertex_types, figure->vertex_count * sizeof(*figure->vertex_types));
        d2d_blob_write(value, figure->bezier_controls, figure->bezier_control_count * sizeof(*figure->bezier_controls));
    }
    d2d_blob_write_value(value, geometry->fill.vertex_count);
    d2d_blob_write(value, geometry->fill.vertices, geometry->fill.vertex_count * sizeof(*geometry->fill.vertices));
    d2d_blob_write_value(value, geometry->fill.face_count);
    d2d_blob_write(value, geometry->fill.faces, geometry->fill.face_count * sizeof(*geometry->fill.faces));
    d2d_blob_write_value(value, geometry->fill.bezier_vertex_count);
    d2d_blob_write(value, geometry->fill.bezier_vertices,
            geometry->fill.bezier_vertex_count * sizeof(*geometry->fill.bezier_vertices));
    d2d_blob_write_value(value, geometry->fill.arc_vertex_count);
    d2d_blob_write(value, geometry->fill.arc_vertices,
            geometry->fill.arc_vertex_count * sizeof(*geometry->fill.arc_vertices));
}

static BOOL d2d_path_geometry_fill_cache_restore(struct d2d_geometry *geometry, const uint8_t *p)
{
    size_t i, count;

    for (i = 0; i < geometry->u.path.figure_count; ++i)
    {
        struct d2d_figure *figure = &geometry->u.path.figures[i];
        size_t vertex_count, control_count;

        d2d_blob_read_value(&p, figure->flags);
        d2d_blob_read_value(&p, figure->bounds);
        d2d_blob_read_value(&p, vertex_count);
        d2d_blob_read_value(&p, control_count);
        if (!d2d_blob_read_array(&p, (void **)&figure->vertices, &figure->vertices_size,
                vertex_count, sizeof(*figure->vertices)))
            return FALSE;
        if (!d2d_blob_read_array(&p, (void **)&figure->vertex_types, &figure->vertex_types_size,
                vertex_count, sizeof(*figure->vertex_types)))
            return FALSE;
        figure->vertex_count = vertex_count;
        if (!d2d_blob_read_array(&p, (void **)&figure->bezier_controls, &figure->bezier_controls_size,
                control_count, sizeof(*figure->bezier_controls)))
            return FALSE;
        figure->bezier_control_count = control_count;
    }

    d2d_blob_read_value(&p, count);
    if (!d2d_blob_read_array(&p, (void **)&geometry->fill.vertices, &count, count, sizeof(*geometry->fill.vertices)))
        return FALSE;
    geometry->fill.vertex_count = count;
    d2d_blob_read_value(&p, count);
    if (!d2d_blob_read_array(&p, (void **)&geometry->fill.faces, &geometry->fill.faces_size,
            count, sizeof(*geometry->fill.faces)))
        return FALSE;
    geometry->fill.face_count = count;
    d2d_blob_read_value(&p, count);
    if (!d2d_blob_read_array(&p, (void **)&geometry->fill.bezier_vertices, &geometry->fill.bezier_vertices_size,
            count, sizeof(*geometry->fill.bezier_vertices)))
        return FALSE;
    geometry->fill.bezier_vertex_count = count;
    d2d_blob_read_value(&p, count);
    if (!d2d_blob_read_array(&p, (void **)&geometry->fill.arc_vertices, &geometry->fill.arc_vertices_size,
            count, sizeof(*geometry->fill.arc_vertices)))
        return FALSE;
    geometry->fill.arc_vertex_count = count;
    return TRUE;
}

static void d2d_fill_cache_init(void)
{
    size_t i;

    if (d2d_fill_cache.initialised)
        return;
    list_init(&d2d_fill_cache.lru);
    for (i = 0; i < D2D_FILL_CACHE_BUCKETS; ++i)
        list_init(&d2d_fill_cache.buckets[i]);
    d2d_fill_cache.initialised = TRUE;
}

static struct d2d_fill_cache_entry *d2d_fill_cache_find(const struct d2d_blob *key, uint32_t hash)
{
    struct d2d_fill_cache_entry *entry;

    LIST_FOR_EACH_ENTRY(entry, &d2d_fill_cache.buckets[hash % D2D_FILL_CACHE_BUCKETS],
            struct d2d_fill_cache_entry, bucket_entry)
    {
        if (entry->hash == hash && entry->key_size == key->size && !memcmp(entry->data, key->data, key->size))
            return entry;
    }
    return NULL;
}

/* Returns TRUE if the geometry was filled from the cache; *hr then says whether
 * copying the entry succeeded. */
static BOOL d2d_fill_cache_lookup(struct d2d_geometry *geometry, const struct d2d_blob *key,
        uint32_t hash, HRESULT *hr)
{
    struct d2d_fill_cache_entry *entry;
    BOOL found = FALSE;

    EnterCriticalSection(&d2d_fill_cache_cs);
    d2d_fill_cache_init();
    if ((entry = d2d_fill_cache_find(key, hash)))
    {
        list_remove(&entry->lru_entry);
        list_add_head(&d2d_fill_cache.lru, &entry->lru_entry);
        *hr = d2d_path_geometry_fill_cache_restore(geometry, entry->data + entry->key_size) ? S_OK : E_OUTOFMEMORY;
        found = TRUE;
    }
    LeaveCriticalSection(&d2d_fill_cache_cs);
    return found;
}

static void d2d_fill_cache_insert(const struct d2d_blob *key, uint32_t hash, const struct d2d_blob *value)
{
    struct d2d_fill_cache_entry *entry;
    size_t size = key->size + value->size;

    if (size > D2D_FILL_CACHE_MAX_ENTRY_SIZE)
        return;
    if (!(entry = malloc(sizeof(*entry))) || !(entry->data = malloc(size)))
    {
        free(entry);
        return;
    }
    memcpy(entry->data, key->data, key->size);
    memcpy(entry->data + key->size, value->data, value->size);
    entry->hash = hash;
    entry->key_size = key->size;
    entry->value_size = value->size;

    EnterCriticalSection(&d2d_fill_cache_cs);
    d2d_fill_cache_init();
    if (d2d_fill_cache_find(key, hash))
    {
        /* Another thread closed the same path meanwhile. */
        LeaveCriticalSection(&d2d_fill_cache_cs);
        free(entry->data);
        free(entry);
        return;
    }
    list_add_head(&d2d_fill_cache.buckets[hash % D2D_FILL_CACHE_BUCKETS], &entry->bucket_entry);
    list_add_head(&d2d_fill_cache.lru, &entry->lru_entry);
    d2d_fill_cache.size += size;
    while (d2d_fill_cache.size > D2D_FILL_CACHE_MAX_SIZE)
    {
        entry = LIST_ENTRY(list_tail(&d2d_fill_cache.lru), struct d2d_fill_cache_entry, lru_entry);
        list_remove(&entry->lru_entry);
        list_remove(&entry->bucket_entry);
        d2d_fill_cache.size -= entry->key_size + entry->value_size;
        free(entry->data);
        free(entry);
    }
    LeaveCriticalSection(&d2d_fill_cache_cs);
}

/* The directions, seen from the vertex before them, of the lines that pass all
 * the vertices left out so far within the tolerance. */
struct d2d_line_cone
{
    BOOL limited;
    double lo_x, lo_y, hi_x, hi_y;
};

/* Whether the line from a to c passes b and the vertices left out before it
 * within the tolerance; the cone is narrowed by b then. The line may end on
 * the way back: what runs out and back along a line encloses no area. */
static BOOL d2d_line_cone_add(struct d2d_line_cone *cone, const D2D1_POINT_2F *a,
        const D2D1_POINT_2F *b, const D2D1_POINT_2F *c, double tolerance)
{
    double x = (double)b->x - a->x, y = (double)b->y - a->y, length = sqrt(x * x + y * y);
    struct d2d_line_cone n = *cone;

    if (length > tolerance)
    {
        double nx = -y / length * tolerance, ny = x / length * tolerance;

        if (n.limited && x * (n.lo_x + n.hi_x) + y * (n.lo_y + n.hi_y) < 0.0)
        {
            x = -x;
            y = -y;
            nx = -nx;
            ny = -ny;
        }
        if (!n.limited || n.lo_x * (y - ny) - n.lo_y * (x - nx) > 0.0)
        {
            n.lo_x = x - nx;
            n.lo_y = y - ny;
        }
        if (!n.limited || n.hi_x * (y + ny) - n.hi_y * (x + nx) < 0.0)
        {
            n.hi_x = x + nx;
            n.hi_y = y + ny;
        }
        n.limited = TRUE;
    }

    x = (double)c->x - a->x;
    y = (double)c->y - a->y;
    if (n.limited && sqrt(x * x + y * y) > tolerance)
    {
        if (x * (n.lo_x + n.hi_x) + y * (n.lo_y + n.hi_y) < 0.0)
        {
            x = -x;
            y = -y;
        }
        /* Written so that a NaN keeps the vertex. */
        if (!(n.lo_x * y - n.lo_y * x >= 0.0 && n.hi_x * y - n.hi_y * x <= 0.0))
            return FALSE;
    }
    *cone = n;
    return TRUE;
}

/* Remove vertices between two lines that lie on the line between their
 * neighbours, to reduce the complexity of the triangulation. This is safe
 * because the outline data is already computed in EndFigure(), and removing
 * such points does not change the filled area. One pass moves the vertices
 * that stay down behind the last one kept; removing them one at a time moved
 * the rest of the figure each time, quadratic in the vertex count (wine-dev
 * issue 572: Serum 2's zoomed oscillator view froze in this loop).
 *
 * A vertex counts as lying on the line within the precision its coordinates
 * have. An absolute limit took every corner of a path in very small units for
 * a straight line. The end of a curve stays, whatever follows it (issue 842). */
static void d2d_path_geometry_remove_collinear_vertices(struct d2d_geometry *geometry)
{
    size_t i;

    for (i = 0; i < geometry->u.path.figure_count; ++i)
    {
        struct d2d_figure *figure = &geometry->u.path.figures[i];
        size_t k, kept, count = figure->vertex_count;
        D2D1_POINT_2F *v = figure->vertices;
        struct d2d_line_cone cone = {0};
        float extent = 0.0f;
        double tolerance;

        if (count < 3)
            continue;

        for (k = 0; k < count; ++k)
            extent = max(extent, max(fabsf(v[k].x), fabsf(v[k].y)));
        tolerance = 2.0 * FLT_EPSILON * extent;

        for (k = kept = 1; k + 1 < count; ++k)
        {
            if (figure->vertex_types[kept - 1] == D2D_VERTEX_TYPE_LINE
                    && figure->vertex_types[k] == D2D_VERTEX_TYPE_LINE
                    && d2d_line_cone_add(&cone, &v[kept - 1], &v[k], &v[k + 1], tolerance))
                continue;
            cone.limited = FALSE;
            v[kept] = v[k];
            figure->vertex_types[kept] = figure->vertex_types[k];
            ++kept;
        }
        v[kept] = v[count - 1];
        figure->vertex_types[kept] = figure->vertex_types[count - 1];
        figure->vertex_count = kept + 1;
    }
}

/* Whether Close() leaves the fill of the path to its first fill; see the
 * comment at d2d_geometry_sink_EndFigure(). */
static BOOL d2d_path_geometry_defer_fill(struct d2d_geometry *geometry)
{
    size_t i, count = 0;

    if (!d2d_lazy_geometry_enabled())
        return FALSE;

    for (i = 0; i < geometry->u.path.figure_count; ++i)
    {
        const struct d2d_figure *figure = &geometry->u.path.figures[i];

        if (figure->bezier_control_count)
            return FALSE;
        if (!(figure->flags & D2D_FIGURE_FLAG_HOLLOW))
            count += figure->vertex_count;
    }
    if (count < D2D_LAZY_VERTEX_COUNT)
        return FALSE;

    TRACE("Deferring the fill of path %p with %Iu vertices to its first fill.\n", geometry, count);
    geometry->u.path.lazy_fill.deferred = TRUE;
    return TRUE;
}

/* Filling a convex figure that stands alone.
 *
 * The steps of Close() look for what a convex figure cannot have: its
 * segments do not cross, its control triangles lie outside its chords and
 * next to each other, and no triangulation has to find out which side of an
 * edge is inside. A rounded rectangle or an ellipse still went through the
 * self-intersection pass, the overlap pass and the constrained Delaunay
 * triangulation, whose incircle test falls through to exact arithmetic for
 * every four vertices of a symmetric figure that lie on one circle. Of the
 * rounded rectangles in Minimal Audio Current's Cluster Delay tap display 57 %
 * stand alone in their path, and closing them took 15 ms of a frame
 * (wine-dev issue 614).
 *
 * Such a figure is filled with a fan around the mean of its vertices, one
 * triangle per edge, and one curve triangle per curve segment with the sign
 * of a control point outside the fill. The figure is left as it is. The fan
 * is around a point inside the figure and not around one of its vertices so
 * that every edge of the outline gets a triangle that reaches into the
 * figure: the fill antialiasing ramps an edge within the triangle it belongs
 * to, and a fan around a vertex puts the two edges next to that vertex into
 * triangles as thin as the first curve piece behind them.
 *
 * The test is exact (d2d_point_ccw()) and strict, and what fails it goes
 * through the steps as before:
 *
 *   - The outline turns the same way from every edge to the next, and the
 *     direction of its edges goes around once: with turns of less than half
 *     a revolution each, the sign of the x component then changes exactly
 *     twice. Runs of collinear vertices fail this.
 *   - The mean of the vertices lies inside every edge, which it does unless
 *     the figure is only a few floats thick.
 *   - Every control point lies outside its own chord, or on it to within the
 *     tolerance below which d2d_geometry_resolve_beziers() emits no curve
 *     triangle, and not outside the two neighbouring edges. The area outside
 *     one edge of a convex polygon and inside its two neighbours meets no
 *     such area of another edge, so no two control triangles overlap.
 *
 * A line of a float or two between two vertices does not count as an edge
 * in these tests; the turn is taken across it, at both of its ends. In 18 %
 * of the rounded rectangles above the corners take up the whole height, and
 * the straight side left between two corners comes out one float long and
 * pointing backwards (y + radius and y + height - radius round differently),
 * which by the letter makes the outline cross itself there. The steps split
 * the control triangles at such a tip against each other down to the
 * tolerance; here the line gets a triangle of the fan like every edge, and
 * the two control triangles next to it overlap by that float.
 *
 * A polygon of three or four vertices is one or two triangles either way and
 * is left to the triangulation, which also keeps
 * d2d_geometry_fill_is_simple() true for a rectangle. WINE_D2D_FILL_FAN=0
 * disables the fan. */
static BOOL d2d_fill_fan_enabled(void)
{
    static int enabled = -1;
    char buf[8];

    if (enabled < 0)
        enabled = !(GetEnvironmentVariableA("WINE_D2D_FILL_FAN", buf, sizeof(buf)) && !strcmp(buf, "0"));
    return enabled;
}

/* Whether the edge from vertex i is a line of a float or two: no longer than
 * two to four floats of its largest coordinate. */
static BOOL d2d_figure_edge_is_tiny(const struct d2d_figure *figure, size_t n, size_t i)
{
    const D2D1_POINT_2F *a = &figure->vertices[i], *b = &figure->vertices[i + 1 == n ? 0 : i + 1];
    float limit;

    if (figure->vertex_types[i] != D2D_VERTEX_TYPE_LINE)
        return FALSE;
    limit = 2.0f * FLT_EPSILON * max(max(fabsf(a->x), fabsf(a->y)), max(fabsf(b->x), fabsf(b->y)));
    return fabsf(a->x - b->x) <= limit && fabsf(a->y - b->y) <= limit;
}

/* n is the number of vertices without the copy of the first one that ends a
 * figure closed by its last segment. Returns the orientation of the figure as
 * the sign d2d_point_ccw() has for its vertices, the centre of the fan and
 * the number of curve triangles. */
static BOOL d2d_figure_is_convex(const struct d2d_figure *figure, size_t n, float *orientation,
        D2D1_POINT_2F *centre, size_t *curve_count)
{
    const D2D1_POINT_2F *v = figure->vertices, *p0, *p1, *q;
    size_t i, j, k, c, edges = 0, changes = 0;
    int sign, first = 0, last = 0;
    float s = 0.0f, turn, sum_x, sum_y;

    /* Summed as offsets from the first vertex: the coordinates of a small
     * figure far from the origin leave few bits for its extent. */
    sum_x = sum_y = 0.0f;
    for (i = 1; i < n; ++i)
    {
        sum_x += v[i].x - v[0].x;
        sum_y += v[i].y - v[0].y;
    }
    centre->x = v[0].x + sum_x / (float)n;
    centre->y = v[0].y + sum_y / (float)n;

    *curve_count = 0;
    for (i = 0, c = 0; i < n; ++i)
    {
        q = NULL;
        if (d2d_vertex_type_is_bezier(figure->vertex_types[i]))
        {
            if (c == figure->bezier_control_count)
                return FALSE;
            q = &figure->bezier_controls[c++];
        }
        else if (figure->vertex_types[i] != D2D_VERTEX_TYPE_LINE)
            return FALSE;
        else if (d2d_figure_edge_is_tiny(figure, n, i))
            continue;
        ++edges;

        /* The turn from this edge to the next one, at both ends of what lies
         * between them. Both walks end at this edge at the latest. */
        p0 = &v[i];
        p1 = &v[i + 1 == n ? 0 : i + 1];
        for (j = i + 1 == n ? 0 : i + 1; d2d_figure_edge_is_tiny(figure, n, j); j = j + 1 == n ? 0 : j + 1)
            ;
        turn = d2d_point_ccw(p0, p1, &v[j + 1 == n ? 0 : j + 1]);
        if (s == 0.0f)
        {
            if (turn > 0.0f)
                s = 1.0f;
            else if (turn < 0.0f)
                s = -1.0f;
            else
                return FALSE;
        }
        if (!(s * turn > 0.0f))
            return FALSE;
        if (p1 != &v[j] && !(s * d2d_point_ccw(p0, &v[j], &v[j + 1 == n ? 0 : j + 1]) > 0.0f))
            return FALSE;

        if ((sign = (p1->x > p0->x) - (p1->x < p0->x)))
        {
            if (!first)
                first = sign;
            else if (sign != last)
                ++changes;
            last = sign;
        }

        if (!(s * d2d_point_ccw(p0, p1, centre) > 0.0f))
            return FALSE;

        if (!q)
            continue;
        for (k = i ? i - 1 : n - 1; d2d_figure_edge_is_tiny(figure, n, k); k = k ? k - 1 : n - 1)
            ;
        if (!(s * d2d_point_ccw(&v[k], &v[k + 1 == n ? 0 : k + 1], q) >= 0.0f))
            return FALSE;
        if (!(s * d2d_point_ccw(&v[j], &v[j + 1 == n ? 0 : j + 1], q) >= 0.0f))
            return FALSE;
        if (d2d_quadratic_is_degenerate(p0, q, p1))
            continue;
        if (!(s * d2d_point_ccw(p0, p1, q) < 0.0f))
            return FALSE;
        ++*curve_count;
    }
    if (c != figure->bezier_control_count)
        return FALSE;
    if (last != first)
        ++changes;
    if (edges < 3 || changes != 2)
        return FALSE;

    *orientation = s;
    return TRUE;
}

static BOOL d2d_figure_fill_fan(const struct d2d_figure *figure, size_t n, struct d2d_fill *fill, HRESULT *hr)
{
    const D2D1_POINT_2F *p0, *p1, *q;
    struct d2d_curve_vertex *b;
    size_t i, c, curve_count;
    D2D1_POINT_2F centre;
    float orientation;

    if (!d2d_figure_is_convex(figure, n, &orientation, &centre, &curve_count))
        return FALSE;

    *hr = E_OUTOFMEMORY;
    if (!(fill->vertices = malloc((n + 1) * sizeof(*fill->vertices))))
        return TRUE;
    if (!d2d_array_reserve((void **)&fill->faces, &fill->faces_size, n, sizeof(*fill->faces))
            || (curve_count && !(fill->bezier_vertices = calloc(3 * curve_count, sizeof(*fill->bezier_vertices)))))
    {
        ERR("Failed to allocate the fill of a convex figure.\n");
        free(fill->vertices);
        fill->vertices = NULL;
        return TRUE;
    }

    memcpy(fill->vertices, figure->vertices, n * sizeof(*fill->vertices));
    fill->vertices[n] = centre;
    fill->vertex_count = n + 1;

    /* Wound like the faces of the triangulation. */
    for (i = 0; i < n; ++i)
    {
        if (orientation > 0.0f)
            d2d_face_set(&fill->faces[i], n, i, i + 1 == n ? 0 : i + 1);
        else
            d2d_face_set(&fill->faces[i], n, i + 1 == n ? 0 : i + 1, i);
    }
    fill->face_count = n;

    for (i = 0, c = 0, b = fill->bezier_vertices; i < n; ++i)
    {
        if (!d2d_vertex_type_is_bezier(figure->vertex_types[i]))
            continue;
        q = &figure->bezier_controls[c++];
        p0 = &figure->vertices[i];
        p1 = &figure->vertices[i + 1 == n ? 0 : i + 1];
        if (d2d_quadratic_is_degenerate(p0, q, p1))
            continue;
        d2d_curve_vertex_set(&b[0], p0, 0.0f, 0.0f, -1.0f);
        d2d_curve_vertex_set(&b[1], q, 0.5f, 0.0f, -1.0f);
        d2d_curve_vertex_set(&b[2], p1, 1.0f, 1.0f, -1.0f);
        b += 3;
    }
    fill->bezier_vertex_count = 3 * curve_count;

    *hr = S_OK;
    return TRUE;
}

/* Returns FALSE if the path is not a single convex figure; it goes through
 * the steps of d2d_path_geometry_close_figures() then. Close() tries this for
 * a path of one figure before it looks into the fill cache, which takes
 * longer than the fan and would keep an entry for every such path. */
static BOOL d2d_path_geometry_fill_convex_figure(struct d2d_geometry *geometry, HRESULT *hr)
{
    const struct d2d_figure *figure;
    BOOL ret;
    size_t n;
#ifdef __i386__
    unsigned int control_word_x87;
#endif

    if (geometry->u.path.figure_count != 1 || !d2d_fill_fan_enabled())
        return FALSE;
    figure = &geometry->u.path.figures[0];
    if (figure->flags & D2D_FIGURE_FLAG_HOLLOW)
        return FALSE;
    n = figure->vertex_count;
    if (n && figure->vertex_types[n - 1] == D2D_VERTEX_TYPE_END)
        --n;
    if (n < 3 || (n < 5 && !figure->bezier_control_count))
        return FALSE;

    /* The predicates are exact in single precision only, see
     * d2d_path_geometry_triangulate(). */
#ifdef __i386__
    control_word_x87 = _controlfp(0, 0);
    _controlfp(_PC_24, _MCW_PC);
#endif
    ret = d2d_figure_fill_fan(figure, n, &geometry->fill, hr);
#ifdef __i386__
    _controlfp(control_word_x87, _MCW_PC);
#endif
    return ret;
}

/* The steps that turn the figures of a path into its fill. */
static HRESULT d2d_path_geometry_close_figures(struct d2d_geometry *geometry, BOOL part)
{
    HRESULT hr;

    if (part && d2d_path_geometry_fill_convex_figure(geometry, &hr))
        return hr;
    if (!d2d_geometry_intersect_self(geometry, part))
        return E_FAIL;
    if (FAILED(hr = d2d_geometry_resolve_beziers(geometry)))
        return hr;
    return d2d_path_geometry_triangulate(geometry);
}

/* Closing a path by its groups of figures.
 *
 * Figures whose bounds lie apart cannot cross each other, share a curve
 * segment or contain one another, so the fill of a path is the fills of its
 * groups of figures with overlapping bounds put together. Close() ran its
 * steps over the whole path, and the triangulation then spans all of it:
 * the divide and conquer merges the figures across the gaps between them,
 * the faces in the gaps are built, classified and thrown away, and every
 * step pays for the size of the path. Minimal Audio Current's Cluster Delay
 * tap display fills thirty-two paths of 28 to 320 rounded rectangles per
 * frame, three quarters of them standing alone and the rest in groups of at
 * most ten; closing them took 70 ms per frame (wine-dev issue 610).
 *
 * The figures are grouped by their bounds, each group goes through the
 * steps as a path of its own, and the fills are appended. The bounds used
 * here include the control points and a margin of the tolerance within
 * which d2d_bezier_segments_coincide() takes two curve segments for the
 * same, so no step can see across groups; touching bounds count as
 * overlapping. The figures of a group keep their order, and
 * d2d_geometry_intersect_self() tests the segment pairs it tests on the
 * whole path, so the figures come out as before. The triangles can differ
 * where the Delaunay criterion has no preference (four points on a
 * circle), and with them which slivers along the outline count as inside.
 *
 * Paths of fewer than D2D_FILL_GROUPS_MIN_FIGURES figures, and paths too
 * small for the grid of d2d_geometry_intersect_self(), are closed whole as
 * before; WINE_D2D_FILL_GROUPS=0 does that for all paths. */
#define D2D_FILL_GROUPS_MIN_FIGURES 16

static BOOL d2d_fill_groups_enabled(void)
{
    static int enabled = -1;
    char buf[8];

    if (enabled < 0)
        enabled = !(GetEnvironmentVariableA("WINE_D2D_FILL_GROUPS", buf, sizeof(buf)) && !strcmp(buf, "0"));
    return enabled;
}

struct d2d_figure_box
{
    D2D1_RECT_F box;
    size_t idx;
};

static int __cdecl d2d_figure_box_compare(const void *a, const void *b)
{
    const struct d2d_figure_box *ba = a, *bb = b;

    if (ba->box.left != bb->box.left)
        return ba->box.left < bb->box.left ? -1 : 1;
    return ba->idx < bb->idx ? -1 : ba->idx > bb->idx;
}

/* An empty figure gets a box that overlaps nothing. */
static BOOL d2d_figure_get_group_box(const struct d2d_figure *figure, D2D1_RECT_F *box)
{
    float margin;
    size_t i;

    box->left = box->top = FLT_MAX;
    box->right = box->bottom = -FLT_MAX;
    if (!figure->vertex_count)
        return TRUE;
    for (i = 0; i < figure->vertex_count; ++i)
        d2d_rect_expand(box, &figure->vertices[i]);
    for (i = 0; i < figure->bezier_control_count; ++i)
        d2d_rect_expand(box, &figure->bezier_controls[i]);
    if (!d2d_rect_is_finite(box))
        return FALSE;
    /* d2d_point_approx_equal() allows 1e-4 times the larger coordinate of
     * one of the two points. */
    margin = 1e-4f * fmaxf(1.0f, fmaxf(fmaxf(fabsf(box->left), fabsf(box->right)),
            fmaxf(fabsf(box->top), fabsf(box->bottom))));
    box->left -= margin;
    box->top -= margin;
    box->right += margin;
    box->bottom += margin;
    return d2d_rect_is_finite(box);
}

static size_t d2d_figure_group_find(size_t *parent, size_t i)
{
    while (parent[i] != i)
    {
        parent[i] = parent[parent[i]];
        i = parent[i];
    }
    return i;
}

/* Returns for every figure the number of its group, the groups numbered by
 * their first figure, or NULL if the path is a single group or grouping it
 * is not worth it. */
static size_t *d2d_path_geometry_group_figures(const struct d2d_geometry *geometry, size_t *group_count)
{
    size_t count = geometry->u.path.figure_count, i, j, k, active_count = 0, tests = 0, budget;
    size_t *parent = NULL, *active = NULL, *group = NULL;
    struct d2d_figure_box *boxes = NULL;

    *group_count = 0;
    if (!(boxes = malloc(count * sizeof(*boxes))) || !(parent = malloc(count * sizeof(*parent)))
            || !(active = malloc(count * sizeof(*active))))
        goto done;
    for (i = 0; i < count; ++i)
    {
        if (!d2d_figure_get_group_box(&geometry->u.path.figures[i], &boxes[i].box))
            goto done;
        boxes[i].idx = i;
        parent[i] = i;
    }
    qsort(boxes, count, sizeof(*boxes), d2d_figure_box_compare);

    /* Sweep along x: a figure is tested against those that reach its left
     * side. Figures stacked on top of each other all do; the path is closed
     * whole when that gets out of hand. */
    budget = 64 * count;
    for (i = 0; i < count; ++i)
    {
        const D2D1_RECT_F *b = &boxes[i].box;

        if (b->left > b->right)
            continue;
        for (j = 0; j < active_count;)
        {
            const D2D1_RECT_F *a = &boxes[active[j]].box;

            if (a->right < b->left)
            {
                active[j] = active[--active_count];
                continue;
            }
            if (++tests > budget)
                goto done;
            if (a->top <= b->bottom && a->bottom >= b->top)
            {
                size_t ra = d2d_figure_group_find(parent, boxes[active[j]].idx);
                size_t rb = d2d_figure_group_find(parent, boxes[i].idx);

                /* The root of a group is its first figure. */
                if (ra != rb)
                    parent[max(ra, rb)] = min(ra, rb);
            }
            ++j;
        }
        active[active_count++] = i;
    }

    if (!(group = malloc(count * sizeof(*group))))
        goto done;
    for (i = 0, k = 0; i < count; ++i)
    {
        if ((j = d2d_figure_group_find(parent, i)) == i)
            group[i] = k++;
        else
            group[i] = group[j];
    }
    *group_count = k;
    if (k < 2)
    {
        free(group);
        group = NULL;
    }

done:
    free(boxes);
    free(parent);
    free(active);
    return group;
}

static void d2d_fill_free_triangles(struct d2d_fill *fill);

/* Returns FALSE if the path was not closed by groups; the caller closes it
 * whole then. */
static BOOL d2d_path_geometry_close_groups(struct d2d_geometry *geometry, HRESULT *hr)
{
    size_t count = geometry->u.path.figure_count, group_count, i, j, g, n, vertices_size = 0;
    size_t *group, *start = NULL, *members = NULL;
    struct d2d_fill *fill = &geometry->fill;
    struct d2d_geometry sub;

    if (count < D2D_FILL_GROUPS_MIN_FIGURES || !d2d_fill_groups_enabled())
        return FALSE;

    /* The groups take the segment pairs of the grid in
     * d2d_geometry_intersect_self(), which the path as a whole has to be
     * large enough for. */
    for (i = 0, n = 0; i < count && n < 16; ++i)
    {
        const struct d2d_figure *figure = &geometry->u.path.figures[i];

        for (j = 0; j < figure->vertex_count && n < 16; ++j)
        {
            if (figure->vertex_types[j] != D2D_VERTEX_TYPE_END)
                ++n;
        }
    }
    if (n < 16)
        return FALSE;

    if (!(group = d2d_path_geometry_group_figures(geometry, &group_count)))
        return FALSE;

    memset(&sub, 0, sizeof(sub));
    sub.u.path.fill_mode = geometry->u.path.fill_mode;
    if (!(start = calloc(group_count + 2, sizeof(*start))) || !(members = malloc(count * sizeof(*members)))
            || !(sub.u.path.figures = malloc(count * sizeof(*sub.u.path.figures))))
    {
        free(group);
        free(start);
        free(members);
        return FALSE;
    }
    for (i = 0; i < count; ++i)
        ++start[group[i] + 2];
    for (g = 0; g < group_count; ++g)
        start[g + 2] += start[g + 1];
    for (i = 0; i < count; ++i)
        members[start[group[i] + 1]++] = i;
    /* The members of group g are now members[start[g]] to members[start[g + 1] - 1]. */

    *hr = S_OK;
    for (g = 0; g < group_count && SUCCEEDED(*hr); ++g)
    {
        /* The figures move into the scratch path and back. */
        n = start[g + 1] - start[g];
        for (j = 0; j < n; ++j)
            sub.u.path.figures[j] = geometry->u.path.figures[members[start[g] + j]];
        sub.u.path.figure_count = n;
        memset(&sub.fill, 0, sizeof(sub.fill));

        *hr = d2d_path_geometry_close_figures(&sub, TRUE);

        for (j = 0; j < n; ++j)
            geometry->u.path.figures[members[start[g] + j]] = sub.u.path.figures[j];

        if (SUCCEEDED(*hr) && (sub.fill.vertex_count || sub.fill.bezier_vertex_count))
        {
            if (!d2d_array_reserve((void **)&fill->vertices, &vertices_size,
                    fill->vertex_count + sub.fill.vertex_count, sizeof(*fill->vertices))
                    || !d2d_array_reserve((void **)&fill->faces, &fill->faces_size,
                    fill->face_count + sub.fill.face_count, sizeof(*fill->faces))
                    || !d2d_array_reserve((void **)&fill->bezier_vertices, &fill->bezier_vertices_size,
                    fill->bezier_vertex_count + sub.fill.bezier_vertex_count, sizeof(*fill->bezier_vertices)))
            {
                ERR("Failed to grow the fill arrays.\n");
                *hr = E_OUTOFMEMORY;
            }
            else
            {
                if (sub.fill.vertex_count)
                    memcpy(&fill->vertices[fill->vertex_count], sub.fill.vertices,
                            sub.fill.vertex_count * sizeof(*fill->vertices));
                for (j = 0; j < sub.fill.face_count; ++j)
                {
                    struct d2d_face *face = &fill->faces[fill->face_count + j];

                    face->v[0] = sub.fill.faces[j].v[0] + fill->vertex_count;
                    face->v[1] = sub.fill.faces[j].v[1] + fill->vertex_count;
                    face->v[2] = sub.fill.faces[j].v[2] + fill->vertex_count;
                }
                if (sub.fill.bezier_vertex_count)
                    memcpy(&fill->bezier_vertices[fill->bezier_vertex_count], sub.fill.bezier_vertices,
                            sub.fill.bezier_vertex_count * sizeof(*fill->bezier_vertices));
                fill->vertex_count += sub.fill.vertex_count;
                fill->face_count += sub.fill.face_count;
                fill->bezier_vertex_count += sub.fill.bezier_vertex_count;
            }
        }
        free(sub.fill.vertices);
        free(sub.fill.faces);
        free(sub.fill.bezier_vertices);
    }

    if (FAILED(*hr))
    {
        d2d_fill_free_triangles(fill);
        free(fill->bezier_vertices);
        fill->bezier_vertices = NULL;
        fill->bezier_vertices_size = 0;
        fill->bezier_vertex_count = 0;
    }
    free(sub.u.path.figures);
    free(group);
    free(start);
    free(members);
    return TRUE;
}

static HRESULT STDMETHODCALLTYPE d2d_geometry_sink_Close(ID2D1GeometrySink *iface)
{
    struct d2d_geometry *geometry = impl_from_ID2D1GeometrySink(iface);
    struct d2d_blob key = {0}, value = {0};
    HRESULT hr = E_FAIL;
    uint32_t hash = 0;
    size_t i;

    TRACE("iface %p.\n", iface);

    if (geometry->u.path.state == D2D_GEOMETRY_STATE_CLOSED)
        return D2DERR_WRONG_STATE;

    if (geometry->u.path.state != D2D_GEOMETRY_STATE_OPEN)
        d2d_geometry_set_error(geometry, D2DERR_WRONG_STATE);

    if (geometry->u.path.state == D2D_GEOMETRY_STATE_ERROR)
        return geometry->u.path.code;

    geometry->u.path.state = D2D_GEOMETRY_STATE_CLOSED;

    /* Flush subnormal coordinates to zero. The orientation and incircle
     * predicates of the triangulation are exact only while no intermediate
     * product underflows; with a coordinate below FLT_MIN they contradict
     * each other, the triangulation skips constraints, a vertex ends up
     * without edges, and Close() fails. Such a coordinate lies within
     * 1.2e-38 of zero, which nothing resolves. */
    for (i = 0; i < geometry->u.path.figure_count; ++i)
    {
        struct d2d_figure *figure = &geometry->u.path.figures[i];
        size_t k;

        for (k = 0; k < figure->vertex_count; ++k)
        {
            if (fabsf(figure->vertices[k].x) < FLT_MIN)
                figure->vertices[k].x = 0.0f;
            if (fabsf(figure->vertices[k].y) < FLT_MIN)
                figure->vertices[k].y = 0.0f;
        }
        for (k = 0; k < figure->bezier_control_count; ++k)
        {
            if (fabsf(figure->bezier_controls[k].x) < FLT_MIN)
                figure->bezier_controls[k].x = 0.0f;
            if (fabsf(figure->bezier_controls[k].y) < FLT_MIN)
                figure->bezier_controls[k].y = 0.0f;
        }
    }

    d2d_path_geometry_remove_collinear_vertices(geometry);

    /* A path this large is tessellated by its first fill, clipped to the target. */
    if (d2d_path_geometry_defer_fill(geometry))
    {
        hr = S_OK;
        goto done;
    }

    if (d2d_path_geometry_fill_convex_figure(geometry, &hr))
        goto done;

    if (d2d_fill_cache_enabled())
    {
        d2d_path_geometry_fill_cache_key(geometry, &key);
        if (!key.failed)
        {
            hash = d2d_fill_cache_hash(key.data, key.size);
            if (d2d_fill_cache_lookup(geometry, &key, hash, &hr))
                goto done;
        }
    }

    if (!d2d_path_geometry_close_groups(geometry, &hr))
        hr = d2d_path_geometry_close_figures(geometry, FALSE);
    if (FAILED(hr))
        goto done;

    if (SUCCEEDED(hr) && key.data && !key.failed)
    {
        d2d_path_geometry_fill_cache_value(geometry, &value);
        if (!value.failed)
            d2d_fill_cache_insert(&key, hash, &value);
    }

done:
    free(key.data);
    free(value.data);
    if (FAILED(hr))
    {
        free(geometry->fill.bezier_vertices);
        geometry->fill.bezier_vertices = NULL;
        geometry->fill.bezier_vertex_count = 0;
        d2d_path_geometry_free_figures(geometry);
        d2d_geometry_set_error(geometry, hr);
    }
    return hr;
}

static void STDMETHODCALLTYPE d2d_geometry_sink_AddLine(ID2D1GeometrySink *iface, D2D1_POINT_2F point)
{
    TRACE("iface %p, point %s.\n", iface, debug_d2d_point_2f(&point));

    d2d_geometry_sink_AddLines(iface, &point, 1);
}

static void STDMETHODCALLTYPE d2d_geometry_sink_AddBezier(ID2D1GeometrySink *iface, const D2D1_BEZIER_SEGMENT *bezier)
{
    TRACE("iface %p, bezier %p.\n", iface, bezier);

    d2d_geometry_sink_AddBeziers(iface, bezier, 1);
}

static void STDMETHODCALLTYPE d2d_geometry_sink_AddQuadraticBezier(ID2D1GeometrySink *iface,
        const D2D1_QUADRATIC_BEZIER_SEGMENT *bezier)
{
    TRACE("iface %p, bezier %p.\n", iface, bezier);

    ID2D1GeometrySink_AddQuadraticBeziers(iface, bezier, 1);
}

static void STDMETHODCALLTYPE d2d_geometry_sink_AddQuadraticBeziers(ID2D1GeometrySink *iface,
        const D2D1_QUADRATIC_BEZIER_SEGMENT *beziers, UINT32 bezier_count)
{
    struct d2d_geometry *geometry = impl_from_ID2D1GeometrySink(iface);

    TRACE("iface %p, beziers %p, bezier_count %u.\n", iface, beziers, bezier_count);

    if (geometry->u.path.state != D2D_GEOMETRY_STATE_FIGURE)
    {
        d2d_geometry_set_error(geometry, D2DERR_WRONG_STATE);
        return;
    }

    if (!d2d_figure_add_quadratic_bezier_segments(geometry, beziers, bezier_count))
    {
        d2d_geometry_set_error(geometry, E_OUTOFMEMORY);
        return;
    }

    geometry->u.path.segment_count += bezier_count;
}


static void STDMETHODCALLTYPE d2d_geometry_sink_AddArc(ID2D1GeometrySink *iface, const D2D1_ARC_SEGMENT *arc)
{
    struct d2d_geometry *geometry = impl_from_ID2D1GeometrySink(iface);

    TRACE("iface %p, arc %p.\n", iface, arc);

    if (geometry->u.path.state != D2D_GEOMETRY_STATE_FIGURE)
    {
        d2d_geometry_set_error(geometry, D2DERR_WRONG_STATE);
        return;
    }

    if (!d2d_figure_add_arc_segment(geometry, arc))
    {
        d2d_geometry_set_error(geometry, E_OUTOFMEMORY);
        return;
    }

    ++geometry->u.path.segment_count;
}

static const struct ID2D1GeometrySinkVtbl d2d_geometry_sink_vtbl =
{
    d2d_geometry_sink_QueryInterface,
    d2d_geometry_sink_AddRef,
    d2d_geometry_sink_Release,
    d2d_geometry_sink_SetFillMode,
    d2d_geometry_sink_SetSegmentFlags,
    d2d_geometry_sink_BeginFigure,
    d2d_geometry_sink_AddLines,
    d2d_geometry_sink_AddBeziers,
    d2d_geometry_sink_EndFigure,
    d2d_geometry_sink_Close,
    d2d_geometry_sink_AddLine,
    d2d_geometry_sink_AddBezier,
    d2d_geometry_sink_AddQuadraticBezier,
    d2d_geometry_sink_AddQuadraticBeziers,
    d2d_geometry_sink_AddArc,
};

static inline struct d2d_geometry *impl_from_ID2D1PathGeometry1(ID2D1PathGeometry1 *iface)
{
    return CONTAINING_RECORD(iface, struct d2d_geometry, ID2D1Geometry_iface);
}

static HRESULT STDMETHODCALLTYPE d2d_path_geometry_QueryInterface(ID2D1PathGeometry1 *iface, REFIID iid, void **out)
{
    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (IsEqualGUID(iid, &IID_ID2D1PathGeometry1)
            || IsEqualGUID(iid, &IID_ID2D1PathGeometry)
            || IsEqualGUID(iid, &IID_ID2D1Geometry)
            || IsEqualGUID(iid, &IID_ID2D1Resource)
            || IsEqualGUID(iid, &IID_IUnknown))
    {
        ID2D1PathGeometry1_AddRef(iface);
        *out = iface;
        return S_OK;
    }

    WARN("%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid(iid));

    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE d2d_path_geometry_AddRef(ID2D1PathGeometry1 *iface)
{
    struct d2d_geometry *geometry = impl_from_ID2D1PathGeometry1(iface);
    ULONG refcount = InterlockedIncrement(&geometry->refcount);

    TRACE("%p increasing refcount to %lu.\n", iface, refcount);

    return refcount;
}

static ULONG STDMETHODCALLTYPE d2d_path_geometry_Release(ID2D1PathGeometry1 *iface)
{
    struct d2d_geometry *geometry = impl_from_ID2D1PathGeometry1(iface);
    ULONG refcount = InterlockedDecrement(&geometry->refcount);

    TRACE("%p decreasing refcount to %lu.\n", iface, refcount);

    if (!refcount)
    {
        d2d_path_geometry_free_figures(geometry);
        d2d_geometry_cleanup(geometry);
        free(geometry);
    }

    return refcount;
}

static void STDMETHODCALLTYPE d2d_path_geometry_GetFactory(ID2D1PathGeometry1 *iface, ID2D1Factory **factory)
{
    struct d2d_geometry *geometry = impl_from_ID2D1PathGeometry1(iface);

    TRACE("iface %p, factory %p.\n", iface, factory);

    ID2D1Factory_AddRef(*factory = geometry->factory);
}

static HRESULT STDMETHODCALLTYPE d2d_path_geometry_GetBounds(ID2D1PathGeometry1 *iface,
        const D2D1_MATRIX_3X2_F *transform, D2D1_RECT_F *bounds)
{
    struct d2d_geometry *geometry = impl_from_ID2D1PathGeometry1(iface);
    size_t i;

    TRACE("iface %p, transform %p, bounds %p.\n", iface, transform, bounds);

    if (geometry->u.path.state != D2D_GEOMETRY_STATE_CLOSED)
        return D2DERR_WRONG_STATE;

    bounds->left = FLT_MAX;
    bounds->top = FLT_MAX;
    bounds->right = -FLT_MAX;
    bounds->bottom = -FLT_MAX;

    if (!transform)
    {
        if (geometry->u.path.bounds.left > geometry->u.path.bounds.right
                && !isinf(geometry->u.path.bounds.left))
        {
            for (i = 0; i < geometry->u.path.figure_count; ++i)
            {
                if (geometry->u.path.figures[i].flags & D2D_FIGURE_FLAG_HOLLOW)
                    continue;
                d2d_rect_union(&geometry->u.path.bounds, &geometry->u.path.figures[i].bounds);
            }
            if (geometry->u.path.bounds.left > geometry->u.path.bounds.right)
            {
                geometry->u.path.bounds.left = INFINITY;
                geometry->u.path.bounds.right = FLT_MAX;
                geometry->u.path.bounds.top = INFINITY;
                geometry->u.path.bounds.bottom = FLT_MAX;
            }
        }

        *bounds = geometry->u.path.bounds;
        return S_OK;
    }

    for (i = 0; i < geometry->u.path.figure_count; ++i)
    {
        const struct d2d_figure *figure = &geometry->u.path.figures[i];
        struct d2d_quadratic_bezier quadratics[D2D_BEZIER_MAX_QUADRATICS];
        enum d2d_vertex_type type = D2D_VERTEX_TYPE_NONE;
        unsigned int k, quadratic_count;
        D2D1_RECT_F bezier_bounds;
        D2D1_POINT_2F p, cubic[4];
        size_t j, bezier_idx;

        if (figure->flags & D2D_FIGURE_FLAG_HOLLOW)
            continue;

        for (j = 0; j < figure->vertex_count; ++j)
        {
            if (figure->vertex_types[j] == D2D_VERTEX_TYPE_NONE)
                continue;

            p = figure->vertices[j];
            type = figure->vertex_types[j];
            d2d_point_transform(&p, transform, p.x, p.y);
            d2d_rect_expand(bounds, &p);
            break;
        }

        for (bezier_idx = 0, ++j; j < figure->vertex_count; ++j)
        {
            enum d2d_vertex_type next_type;

            if ((next_type = figure->vertex_types[j]) == D2D_VERTEX_TYPE_NONE
                    || d2d_vertex_type_is_split_bezier(next_type))
                continue;

            switch (type)
            {
                case D2D_VERTEX_TYPE_LINE:
                    p = figure->vertices[j];
                    d2d_point_transform(&p, transform, p.x, p.y);
                    d2d_rect_expand(bounds, &p);
                    break;

                case D2D_VERTEX_TYPE_BEZIER:
                    cubic[0] = p;
                    cubic[1] = figure->original_bezier_controls[bezier_idx++];
                    d2d_point_transform(&cubic[1], transform, cubic[1].x, cubic[1].y);
                    cubic[2] = figure->original_bezier_controls[bezier_idx++];
                    d2d_point_transform(&cubic[2], transform, cubic[2].x, cubic[2].y);
                    cubic[3] = figure->vertices[j];
                    d2d_point_transform(&cubic[3], transform, cubic[3].x, cubic[3].y);

                    /* Bound the same chain of quadratics the figure itself is
                     * built from. A single reduced quadratic cannot follow the
                     * cubic through an inflection, so the rectangle it reports
                     * can leave part of the curve outside. */
                    quadratic_count = d2d_cubic_bezier_to_quadratics(cubic, quadratics);
                    for (k = 0; k < quadratic_count; ++k)
                    {
                        d2d_rect_get_bezier_bounds(&bezier_bounds, &quadratics[k].p0,
                                &quadratics[k].control, &quadratics[k].p2);
                        d2d_rect_union(bounds, &bezier_bounds);
                    }
                    p = cubic[3];
                    break;

                default:
                    FIXME("Unhandled vertex type %#x.\n", type);
                    p = figure->vertices[j];
                    d2d_point_transform(&p, transform, p.x, p.y);
                    d2d_rect_expand(bounds, &p);
                    break;
            }

            type = next_type;
        }
    }

    if (bounds->left > bounds->right)
    {
        bounds->left = INFINITY;
        bounds->right = FLT_MAX;
        bounds->top = INFINITY;
        bounds->bottom = FLT_MAX;
    }

    return S_OK;
}

/* Conservative approximation of the widened bounding box.
 *
 * The real widened bounds enclose the stroke outline, which can exceed the fill
 * outline by up to half the stroke width — and, for miter joins at sharp
 * corners, by up to miter_limit * half_width. Callers use widened bounds for
 * invalidation regions and clipping, where a slightly large rectangle is
 * correct and safe; a too-small one would drop dirty pixels. The previous stub
 * returned no bounds at all (E_NOTIMPL), so this approximation is never a
 * regression. */
static void d2d_geometry_widen_bounds(const D2D1_RECT_F *fill_bounds, float stroke_width,
        ID2D1StrokeStyle *stroke_style, D2D1_RECT_F *bounds)
{
    float half_width = stroke_width * 0.5f;
    float expand = half_width;

    if (stroke_style)
    {
        D2D1_LINE_JOIN join = ID2D1StrokeStyle_GetLineJoin(stroke_style);
        if (join == D2D1_LINE_JOIN_MITER || join == D2D1_LINE_JOIN_MITER_OR_BEVEL)
        {
            float miter_limit = ID2D1StrokeStyle_GetMiterLimit(stroke_style);
            if (miter_limit > 1.0f && half_width * miter_limit > expand)
                expand = half_width * miter_limit;
        }
    }

    bounds->left = fill_bounds->left - expand;
    bounds->top = fill_bounds->top - expand;
    bounds->right = fill_bounds->right + expand;
    bounds->bottom = fill_bounds->bottom + expand;
}

static HRESULT STDMETHODCALLTYPE d2d_path_geometry_GetWidenedBounds(ID2D1PathGeometry1 *iface, float stroke_width,
        ID2D1StrokeStyle *stroke_style, const D2D1_MATRIX_3X2_F *transform, float tolerance, D2D1_RECT_F *bounds)
{
    D2D1_RECT_F fill_bounds;
    HRESULT hr;

    TRACE("iface %p, stroke_width %.8e, stroke_style %p, transform %p, tolerance %.8e, bounds %p.\n",
            iface, stroke_width, stroke_style, transform, tolerance, bounds);

    if (tolerance <= 0.0f)
        tolerance = D2D1_DEFAULT_FLATTENING_TOLERANCE;

    if (FAILED(hr = ID2D1PathGeometry1_GetBounds(iface, transform, &fill_bounds)))
        return hr;

    d2d_geometry_widen_bounds(&fill_bounds, stroke_width, stroke_style, bounds);

    return S_OK;
}

/* Dashed strokes only cover part of the path, so a point sitting in a gap is
 * not on the stroke. The dash pattern is measured in multiples of the stroke
 * width along the path, which means the work happens in geometry space, before
 * the transformation. */
#define D2D_MAX_DASHES 32

struct d2d_dash_pattern
{
    float dashes[D2D_MAX_DASHES];
    unsigned int count;
    float period;
    float offset;
    float cap_extend;
};

static BOOL d2d_dash_pattern_init(struct d2d_dash_pattern *pattern, ID2D1StrokeStyle *stroke_style,
        float stroke_width)
{
    D2D1_CAP_STYLE dash_cap;
    unsigned int i, count;

    if (!stroke_style || ID2D1StrokeStyle_GetDashStyle(stroke_style) == D2D1_DASH_STYLE_SOLID)
        return FALSE;

    if (!(count = ID2D1StrokeStyle_GetDashesCount(stroke_style)) || count > D2D_MAX_DASHES)
    {
        if (count)
            FIXME("Ignoring dash pattern with %u entries.\n", count);
        return FALSE;
    }

    ID2D1StrokeStyle_GetDashes(stroke_style, pattern->dashes, count);
    pattern->count = count;

    /* The pattern alternates dash, gap, dash, …; an odd entry count means the
     * sequence repeats shifted, which is handled by doubling it. */
    if (count & 1)
    {
        if (count * 2 > D2D_MAX_DASHES)
            return FALSE;
        memcpy(&pattern->dashes[count], pattern->dashes, count * sizeof(*pattern->dashes));
        pattern->count = count * 2;
    }

    pattern->period = 0.0f;
    for (i = 0; i < pattern->count; ++i)
    {
        /* Dash lengths are multiples of the stroke width. */
        pattern->dashes[i] *= stroke_width;
        pattern->period += pattern->dashes[i];
    }

    if (pattern->period <= 0.0f)
        return FALSE;

    pattern->offset = ID2D1StrokeStyle_GetDashOffset(stroke_style) * stroke_width;
    pattern->offset = fmodf(pattern->offset, pattern->period);
    if (pattern->offset < 0.0f)
        pattern->offset += pattern->period;

    /* A flat dash cap ends the dash exactly; square and round caps extend it by
     * half the stroke width. Round caps are approximated by that extension,
     * which is a superset of the half disc — the difference is confined to the
     * corners. */
    dash_cap = ID2D1StrokeStyle_GetDashCap(stroke_style);
    pattern->cap_extend = dash_cap == D2D1_CAP_STYLE_FLAT ? 0.0f : stroke_width * 0.5f;

    return TRUE;
}

/* Test the part of [start, end] that the dash pattern actually paints. The
 * segment covers the path from arc length "pos" onwards. */
static BOOL d2d_dash_pattern_test_segment(const struct d2d_dash_pattern *pattern,
        const D2D1_POINT_2F *q, const D2D1_POINT_2F *start, const D2D1_POINT_2F *end,
        const D2D1_MATRIX_3X2_F *transform, float stroke_width, float tolerance, float *pos)
{
    float length, covered, dash_start, dash_end;
    D2D1_POINT_2F dir, p0, p1;
    unsigned int i;

    d2d_point_subtract(&dir, end, start);
    if ((length = d2d_point_length(&dir)) == 0.0f)
        return FALSE;
    d2d_point_scale(&dir, 1.0f / length);

    /* Walk the pattern from where this segment starts. */
    covered = -fmodf(*pos + pattern->offset, pattern->period);
    i = 0;
    while (covered + pattern->dashes[i] <= 0.0f)
    {
        covered += pattern->dashes[i];
        i = (i + 1) % pattern->count;
    }

    for (; covered < length; i = (i + 1) % pattern->count)
    {
        float next = covered + pattern->dashes[i];

        /* Even entries are dashes, odd ones gaps. */
        if (!(i & 1))
        {
            dash_start = covered - pattern->cap_extend;
            dash_end = next + pattern->cap_extend;

            if (dash_start < 0.0f)
                dash_start = 0.0f;
            if (dash_end > length)
                dash_end = length;

            if (dash_end > dash_start)
            {
                p0.x = start->x + dir.x * dash_start;
                p0.y = start->y + dir.y * dash_start;
                p1.x = start->x + dir.x * dash_end;
                p1.y = start->y + dir.y * dash_end;

                if (d2d_point_on_line_segment(q, &p0, &p1, transform, stroke_width * 0.5f, tolerance))
                {
                    *pos += length;
                    return TRUE;
                }
            }
        }

        covered = next;
    }

    *pos += length;
    return FALSE;
}

/* Flatten a Bézier segment into line segments and run the dash test on each of
 * them, so that the arc length keeps accumulating across the curve. */
static BOOL d2d_dash_pattern_test_bezier(const struct d2d_dash_pattern *pattern,
        const D2D1_POINT_2F *q, const D2D1_POINT_2F *p0, const D2D1_BEZIER_SEGMENT *b,
        const D2D1_MATRIX_3X2_F *transform, float stroke_width, float tolerance, float *pos,
        unsigned int depth)
{
    D2D1_BEZIER_SEGMENT b0, b1;
    D2D1_POINT_2F m;
    float d;

    /* Same deviation estimate and subdivision as d2d_geometry_flatten_cubic().
     * The depth limit keeps pathological curves bounded. */
    d2d_point_lerp(&m, p0, &b->point2, 0.5f);
    d2d_point_subtract(&m, &b->point1, &m);
    d = fabsf(m.x) + fabsf(m.y);
    d2d_point_lerp(&m, &b->point1, &b->point3, 0.5f);
    d2d_point_subtract(&m, &b->point2, &m);
    d += fabsf(m.x) + fabsf(m.y);

    if (depth >= 16 || d < tolerance)
        return d2d_dash_pattern_test_segment(pattern, q, p0, &b->point3, transform,
                stroke_width, tolerance, pos);

    d2d_point_lerp(&m, &b->point1, &b->point2, 0.5f);

    b1.point3 = b->point3;
    d2d_point_lerp(&b1.point2, &b1.point3, &b->point2, 0.5f);
    d2d_point_lerp(&b1.point1, &b1.point2, &m, 0.5f);

    d2d_point_lerp(&b0.point1, p0, &b->point1, 0.5f);
    d2d_point_lerp(&b0.point2, &b0.point1, &m, 0.5f);
    d2d_point_lerp(&b0.point3, &b0.point2, &b1.point1, 0.5f);

    if (d2d_dash_pattern_test_bezier(pattern, q, p0, &b0, transform, stroke_width,
            tolerance, pos, depth + 1))
        return TRUE;
    return d2d_dash_pattern_test_bezier(pattern, q, &b0.point3, &b1, transform, stroke_width,
            tolerance, pos, depth + 1);
}

static BOOL d2d_path_geometry_dashed_stroke_contains_point(const struct d2d_geometry *geometry,
        const D2D1_POINT_2F *q, const struct d2d_dash_pattern *pattern, float stroke_width,
        const D2D1_MATRIX_3X2_F *transform, float tolerance)
{
    enum d2d_vertex_type type;
    unsigned int i, j, bezier_idx;
    D2D1_BEZIER_SEGMENT b;
    D2D1_POINT_2F p, p1;
    float pos;

    for (i = 0; i < geometry->u.path.figure_count; ++i)
    {
        const struct d2d_figure *figure = &geometry->u.path.figures[i];

        type = D2D_VERTEX_TYPE_NONE;
        for (j = 0; j < figure->vertex_count; ++j)
        {
            if (figure->vertex_types[j] == D2D_VERTEX_TYPE_NONE)
                continue;

            p = figure->vertices[j];
            type = figure->vertex_types[j];
            break;
        }

        /* Each figure restarts the dash pattern. */
        pos = 0.0f;

        for (bezier_idx = 0, ++j; j < figure->vertex_count; ++j)
        {
            enum d2d_vertex_type next_type;

            if ((next_type = figure->vertex_types[j]) == D2D_VERTEX_TYPE_NONE
                    || d2d_vertex_type_is_split_bezier(next_type))
                continue;

            switch (type)
            {
                case D2D_VERTEX_TYPE_LINE:
                    p1 = figure->vertices[j];
                    if (d2d_dash_pattern_test_segment(pattern, q, &p, &p1, transform,
                            stroke_width, tolerance, &pos))
                        return TRUE;
                    p = p1;
                    break;

                case D2D_VERTEX_TYPE_BEZIER:
                    b.point1 = figure->original_bezier_controls[bezier_idx++];
                    b.point2 = figure->original_bezier_controls[bezier_idx++];
                    b.point3 = figure->vertices[j];
                    if (d2d_dash_pattern_test_bezier(pattern, q, &p, &b, transform,
                            stroke_width, tolerance, &pos, 0))
                        return TRUE;
                    p = b.point3;
                    break;

                default:
                    FIXME("Unhandled vertex type %#x.\n", type);
                    p = figure->vertices[j];
                    break;
            }
            type = next_type;
        }

        if (type == D2D_VERTEX_TYPE_LINE && figure->flags & D2D_FIGURE_FLAG_CLOSED)
        {
            p1 = figure->vertices[0];
            if (d2d_dash_pattern_test_segment(pattern, q, &p, &p1, transform,
                    stroke_width, tolerance, &pos))
                return TRUE;
        }
    }

    return FALSE;
}

static HRESULT STDMETHODCALLTYPE d2d_path_geometry_StrokeContainsPoint(ID2D1PathGeometry1 *iface,
        D2D1_POINT_2F point, float stroke_width, ID2D1StrokeStyle *stroke_style, const D2D1_MATRIX_3X2_F *transform,
        float tolerance, BOOL *contains)
{
    struct d2d_geometry *geometry = impl_from_ID2D1PathGeometry1(iface);
    enum d2d_vertex_type type = D2D_VERTEX_TYPE_NONE;
    struct d2d_dash_pattern dash_pattern;
    unsigned int i, j, bezier_idx;
    D2D1_BEZIER_SEGMENT b;
    D2D1_POINT_2F p, p1;

    TRACE("iface %p, point %s, stroke_width %.8e, stroke_style %p, transform %p, tolerance %.8e, contains %p.\n",
            iface, debug_d2d_point_2f(&point), stroke_width, stroke_style, transform, tolerance, contains);

    if (!transform)
        transform = &identity;

    if (tolerance <= 0.0f)
        tolerance = D2D1_DEFAULT_FLATTENING_TOLERANCE;

    /* A dashed stroke only covers part of the path. Solid strokes keep taking
     * the plain path below, so the common case is unaffected. Line joins and
     * the caps at the ends of a figure are still not taken into account. */
    if (d2d_dash_pattern_init(&dash_pattern, stroke_style, stroke_width))
    {
        *contains = d2d_path_geometry_dashed_stroke_contains_point(geometry, &point,
                &dash_pattern, stroke_width, transform, tolerance);
        TRACE("-> %#x.\n", *contains);
        return S_OK;
    }

    *contains = FALSE;
    for (i = 0; i < geometry->u.path.figure_count; ++i)
    {
        const struct d2d_figure *figure = &geometry->u.path.figures[i];

        for (j = 0; j < figure->vertex_count; ++j)
        {
            if (figure->vertex_types[j] == D2D_VERTEX_TYPE_NONE)
                continue;

            p = figure->vertices[j];
            type = figure->vertex_types[j];
            break;
        }

        for (bezier_idx = 0, ++j; j < figure->vertex_count; ++j)
        {
            enum d2d_vertex_type next_type;

            if ((next_type = figure->vertex_types[j]) == D2D_VERTEX_TYPE_NONE
                    || d2d_vertex_type_is_split_bezier(next_type))
                continue;

            switch (type)
            {
                case D2D_VERTEX_TYPE_LINE:
                    p1 = figure->vertices[j];
                    *contains = d2d_point_on_line_segment(&point, &p, &p1, transform, stroke_width * 0.5f, tolerance);
                    p = p1;
                    break;

                case D2D_VERTEX_TYPE_BEZIER:
                    b.point1 = figure->original_bezier_controls[bezier_idx++];
                    b.point2 = figure->original_bezier_controls[bezier_idx++];
                    b.point3 = figure->vertices[j];
                    *contains = d2d_point_on_bezier_segment(&point, &p, &b, transform, stroke_width, tolerance);
                    p = b.point3;
                    break;

                default:
                    FIXME("Unhandled vertex type %#x.\n", type);
                    p = figure->vertices[j];
                    break;
            }
            if (*contains)
                return S_OK;
            type = next_type;
        }

        if (type == D2D_VERTEX_TYPE_LINE)
        {
            p1 = figure->vertices[0];
            if (figure->flags & D2D_FIGURE_FLAG_CLOSED)
                *contains = d2d_point_on_line_segment(&point, &p, &p1, transform, stroke_width * 0.5f, tolerance);
        }

        if (*contains)
            return S_OK;
    }

    return S_OK;
}

/* FillContainsPoint() for the geometries that Simplify() gives the outline of.
 *
 * Windows takes a point as inside when it lies in the filled area, or when it
 * is less than the tolerance away from the outline of a filled figure, on
 * either side of it. Both hold after the transform, a tolerance that is not
 * positive means the default, and the open end of a figure is closed. An
 * outline without area counts too: a line, or a figure that cancels another.
 *
 * The outline is not flattened as a whole. A curve is only split where the
 * point is within the tolerance of the bounds of its control points. Anywhere
 * else a ray from the point to the right crosses the curve as often as its
 * chord, counted with the direction. */
#define D2D_CONTAINS_MAX_DEPTH 16

struct d2d_contains_sink
{
    ID2D1SimplifiedGeometrySink ID2D1SimplifiedGeometrySink_iface;
    D2D1_FILL_MODE fill_mode;
    /* The points of the figure are kept relative to the point tested. */
    D2D1_POINT_2F point, first, last;
    float tolerance;
    BOOL filled, on_outline;
    int crossings, winding;
};

static inline struct d2d_contains_sink *contains_sink_from_ID2D1SimplifiedGeometrySink(
        ID2D1SimplifiedGeometrySink *iface)
{
    return CONTAINING_RECORD(iface, struct d2d_contains_sink, ID2D1SimplifiedGeometrySink_iface);
}

static void d2d_contains_sink_line(struct d2d_contains_sink *sink, const D2D1_POINT_2F *p0, const D2D1_POINT_2F *p1)
{
    D2D1_POINT_2F v, q = *p0;
    float l, t;

    /* Neither crossed by the ray, which runs to the right, nor near. */
    if ((p0->y > sink->tolerance && p1->y > sink->tolerance)
            || (p0->y < -sink->tolerance && p1->y < -sink->tolerance)
            || (p0->x < -sink->tolerance && p1->x < -sink->tolerance))
        return;

    d2d_point_subtract(&v, p1, p0);

    if ((0.0f < p0->y) != (0.0f < p1->y) && -p0->x < v.x * (-p0->y / v.y))
    {
        ++sink->crossings;
        sink->winding += 0.0f < p0->y ? 1 : -1;
    }

    /* The point of the line closest to the point tested. */
    if ((l = d2d_point_dot(&v, &v)) > 0.0f)
    {
        t = min(max(-d2d_point_dot(p0, &v) / l, 0.0f), 1.0f);
        q.x += t * v.x;
        q.y += t * v.y;
    }
    if (d2d_point_dot(&q, &q) < sink->tolerance * sink->tolerance)
        sink->on_outline = TRUE;
}

static void d2d_contains_sink_cubic(struct d2d_contains_sink *sink, const D2D1_POINT_2F *p0,
        const D2D1_BEZIER_SEGMENT *b, unsigned int depth)
{
    D2D1_BEZIER_SEGMENT b0, b1;
    D2D1_RECT_F bounds;
    D2D1_POINT_2F q;
    float d, limit;

    if (sink->on_outline)
        return;

    bounds.left = bounds.right = p0->x;
    bounds.top = bounds.bottom = p0->y;
    d2d_rect_expand(&bounds, &b->point1);
    d2d_rect_expand(&bounds, &b->point2);
    d2d_rect_expand(&bounds, &b->point3);

    if (bounds.top > sink->tolerance || bounds.bottom < -sink->tolerance || bounds.right < -sink->tolerance)
        return;
    if (bounds.left > sink->tolerance)
    {
        d2d_contains_sink_line(sink, p0, &b->point3);
        return;
    }

    /* The deviation from the chord, see d2d_geometry_flatten_cubic(). */
    d2d_point_lerp(&q, p0, &b->point2, 0.5f);
    d2d_point_subtract(&q, &b->point1, &q);
    d = fabsf(q.x) + fabsf(q.y);
    d2d_point_lerp(&q, &b->point1, &b->point3, 0.5f);
    d2d_point_subtract(&q, &b->point2, &q);
    d += fabsf(q.x) + fabsf(q.y);
    limit = 0.01f * sink->tolerance;

    /* Written so that a NaN ends the recursion. */
    if (depth >= D2D_CONTAINS_MAX_DEPTH || !(d > limit))
    {
        d2d_contains_sink_line(sink, p0, &b->point3);
        return;
    }

    d2d_point_lerp(&q, &b->point1, &b->point2, 0.5f);

    b1.point3 = b->point3;
    d2d_point_lerp(&b1.point2, &b1.point3, &b->point2, 0.5f);
    d2d_point_lerp(&b1.point1, &b1.point2, &q, 0.5f);

    d2d_point_lerp(&b0.point1, p0, &b->point1, 0.5f);
    d2d_point_lerp(&b0.point2, &b0.point1, &q, 0.5f);
    d2d_point_lerp(&b0.point3, &b0.point2, &b1.point1, 0.5f);

    d2d_contains_sink_cubic(sink, p0, &b0, depth + 1);
    d2d_contains_sink_cubic(sink, &b0.point3, &b1, depth + 1);
}

static HRESULT STDMETHODCALLTYPE d2d_contains_sink_QueryInterface(ID2D1SimplifiedGeometrySink *iface,
        REFIID iid, void **out)
{
    if (IsEqualGUID(iid, &IID_ID2D1SimplifiedGeometrySink)
            || IsEqualGUID(iid, &IID_IUnknown))
    {
        *out = iface;
        return S_OK;
    }

    *out = NULL;
    return E_NOINTERFACE;
}

/* The sink lives on the stack of the caller. */
static ULONG STDMETHODCALLTYPE d2d_contains_sink_AddRef(ID2D1SimplifiedGeometrySink *iface)
{
    return 2;
}

static ULONG STDMETHODCALLTYPE d2d_contains_sink_Release(ID2D1SimplifiedGeometrySink *iface)
{
    return 1;
}

static void STDMETHODCALLTYPE d2d_contains_sink_SetFillMode(ID2D1SimplifiedGeometrySink *iface, D2D1_FILL_MODE mode)
{
    contains_sink_from_ID2D1SimplifiedGeometrySink(iface)->fill_mode = mode;
}

static void STDMETHODCALLTYPE d2d_contains_sink_SetSegmentFlags(ID2D1SimplifiedGeometrySink *iface,
        D2D1_PATH_SEGMENT flags)
{
}

static void STDMETHODCALLTYPE d2d_contains_sink_BeginFigure(ID2D1SimplifiedGeometrySink *iface,
        D2D1_POINT_2F start_point, D2D1_FIGURE_BEGIN figure_begin)
{
    struct d2d_contains_sink *sink = contains_sink_from_ID2D1SimplifiedGeometrySink(iface);

    sink->filled = figure_begin == D2D1_FIGURE_BEGIN_FILLED;
    d2d_point_subtract(&sink->first, &start_point, &sink->point);
    sink->last = sink->first;
}

static void STDMETHODCALLTYPE d2d_contains_sink_AddLines(ID2D1SimplifiedGeometrySink *iface,
        const D2D1_POINT_2F *points, UINT32 count)
{
    struct d2d_contains_sink *sink = contains_sink_from_ID2D1SimplifiedGeometrySink(iface);
    D2D1_POINT_2F p;

    if (!sink->filled || sink->on_outline)
        return;

    for (UINT32 i = 0; i < count; ++i)
    {
        d2d_point_subtract(&p, &points[i], &sink->point);
        d2d_contains_sink_line(sink, &sink->last, &p);
        sink->last = p;
    }
}

static void STDMETHODCALLTYPE d2d_contains_sink_AddBeziers(ID2D1SimplifiedGeometrySink *iface,
        const D2D1_BEZIER_SEGMENT *beziers, UINT32 count)
{
    struct d2d_contains_sink *sink = contains_sink_from_ID2D1SimplifiedGeometrySink(iface);
    D2D1_BEZIER_SEGMENT b;

    if (!sink->filled || sink->on_outline)
        return;

    for (UINT32 i = 0; i < count; ++i)
    {
        d2d_point_subtract(&b.point1, &beziers[i].point1, &sink->point);
        d2d_point_subtract(&b.point2, &beziers[i].point2, &sink->point);
        d2d_point_subtract(&b.point3, &beziers[i].point3, &sink->point);
        d2d_contains_sink_cubic(sink, &sink->last, &b, 0);
        sink->last = b.point3;
    }
}

static void STDMETHODCALLTYPE d2d_contains_sink_EndFigure(ID2D1SimplifiedGeometrySink *iface,
        D2D1_FIGURE_END figure_end)
{
    struct d2d_contains_sink *sink = contains_sink_from_ID2D1SimplifiedGeometrySink(iface);

    if (sink->filled && !sink->on_outline)
        d2d_contains_sink_line(sink, &sink->last, &sink->first);
}

static HRESULT STDMETHODCALLTYPE d2d_contains_sink_Close(ID2D1SimplifiedGeometrySink *iface)
{
    return S_OK;
}

static const struct ID2D1SimplifiedGeometrySinkVtbl d2d_contains_sink_vtbl =
{
    d2d_contains_sink_QueryInterface,
    d2d_contains_sink_AddRef,
    d2d_contains_sink_Release,
    d2d_contains_sink_SetFillMode,
    d2d_contains_sink_SetSegmentFlags,
    d2d_contains_sink_BeginFigure,
    d2d_contains_sink_AddLines,
    d2d_contains_sink_AddBeziers,
    d2d_contains_sink_EndFigure,
    d2d_contains_sink_Close,
};

static BOOL d2d_contains_point_is_nan(const D2D1_POINT_2F *point, const D2D1_MATRIX_3X2_F *transform)
{
    if (isnan(point->x) || isnan(point->y))
        return TRUE;
    return transform && (isnan(transform->_11) || isnan(transform->_12) || isnan(transform->_21)
            || isnan(transform->_22) || isnan(transform->_31) || isnan(transform->_32));
}

static HRESULT d2d_geometry_fill_contains_point(ID2D1Geometry *geometry, D2D1_POINT_2F point,
        const D2D1_MATRIX_3X2_F *transform, float tolerance, BOOL *contains)
{
    struct d2d_contains_sink sink =
    {
        .ID2D1SimplifiedGeometrySink_iface.lpVtbl = &d2d_contains_sink_vtbl,
        .fill_mode = D2D1_FILL_MODE_ALTERNATE,
        .point = point,
        .tolerance = tolerance > 0.0f ? tolerance : D2D1_DEFAULT_FLATTENING_TOLERANCE,
    };
    HRESULT hr;

    if (d2d_contains_point_is_nan(&point, transform))
        return D2DERR_BAD_NUMBER;

    if (FAILED(hr = ID2D1Geometry_Simplify(geometry, D2D1_GEOMETRY_SIMPLIFICATION_OPTION_CUBICS_AND_LINES,
            transform, sink.tolerance, &sink.ID2D1SimplifiedGeometrySink_iface)))
        return hr;

    *contains = sink.on_outline
            || (sink.fill_mode == D2D1_FILL_MODE_ALTERNATE ? sink.crossings & 1 : !!sink.winding);
    TRACE("-> %#x.\n", *contains);

    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d2d_path_geometry_FillContainsPoint(ID2D1PathGeometry1 *iface,
        D2D1_POINT_2F point, const D2D1_MATRIX_3X2_F *transform, float tolerance, BOOL *contains)
{
    struct d2d_geometry *geometry = impl_from_ID2D1PathGeometry1(iface);

    TRACE("iface %p, point %s, transform %p, tolerance %.8e, contains %p.\n",
            iface, debug_d2d_point_2f(&point), transform, tolerance, contains);

    if (geometry->u.path.state != D2D_GEOMETRY_STATE_CLOSED)
        return D2DERR_WRONG_STATE;

    return d2d_geometry_fill_contains_point(&geometry->ID2D1Geometry_iface, point, transform, tolerance, contains);
}

static HRESULT STDMETHODCALLTYPE d2d_path_geometry_CompareWithGeometry(ID2D1PathGeometry1 *iface,
        ID2D1Geometry *geometry, const D2D1_MATRIX_3X2_F *transform, float tolerance, D2D1_GEOMETRY_RELATION *relation)
{
    FIXME("iface %p, geometry %p, transform %p, tolerance %.8e, relation %p stub!\n",
            iface, geometry, transform, tolerance, relation);

    return E_NOTIMPL;
}

static void d2d_geometry_flatten_cubic(ID2D1SimplifiedGeometrySink *sink, const D2D1_POINT_2F *p0,
        const D2D1_BEZIER_SEGMENT *b, float tolerance)
{
    D2D1_BEZIER_SEGMENT b0, b1;
    D2D1_POINT_2F q;
    float d;

    /* It's certainly possible to calculate the maximum deviation of the
     * approximation from the curve, but it's a little involved. Instead, note
     * that if the control points were evenly spaced and collinear, p1 would
     * be exactly between p0 and p2, and p2 would be exactly between p1 and
     * p3. The deviation is a decent enough approximation, and much easier to
     * calculate.
     *
     * p1' = (p0 + p2) / 2
     * p2' = (p1 + p3) / 2
     *   d = ‖p1 - p1'‖₁ + ‖p2 - p2'‖₁ */
    d2d_point_lerp(&q, p0, &b->point2, 0.5f);
    d2d_point_subtract(&q, &b->point1, &q);
    d = fabsf(q.x) + fabsf(q.y);
    d2d_point_lerp(&q, &b->point1, &b->point3, 0.5f);
    d2d_point_subtract(&q, &b->point2, &q);
    d += fabsf(q.x) + fabsf(q.y);
    if (d < tolerance)
    {
        ID2D1SimplifiedGeometrySink_AddLines(sink, &b->point3, 1);
        return;
    }

    d2d_point_lerp(&q, &b->point1, &b->point2, 0.5f);

    b1.point3 = b->point3;
    d2d_point_lerp(&b1.point2, &b1.point3, &b->point2, 0.5f);
    d2d_point_lerp(&b1.point1, &b1.point2, &q, 0.5f);

    d2d_point_lerp(&b0.point1, p0, &b->point1, 0.5f);
    d2d_point_lerp(&b0.point2, &b0.point1, &q, 0.5f);
    d2d_point_lerp(&b0.point3, &b0.point2, &b1.point1, 0.5f);

    d2d_geometry_flatten_cubic(sink, p0, &b0, tolerance);
    ID2D1SimplifiedGeometrySink_SetSegmentFlags(sink, D2D1_PATH_SEGMENT_FORCE_ROUND_LINE_JOIN);
    d2d_geometry_flatten_cubic(sink, &b0.point3, &b1, tolerance);
    ID2D1SimplifiedGeometrySink_SetSegmentFlags(sink, D2D1_PATH_SEGMENT_NONE);
}

static void d2d_figure_simplify(const struct d2d_figure *figure,
        D2D1_GEOMETRY_SIMPLIFICATION_OPTION option, const D2D1_MATRIX_3X2_F *transform,
        float tolerance, ID2D1SimplifiedGeometrySink *sink)
{
    enum d2d_vertex_type type = D2D_VERTEX_TYPE_NONE;
    D2D1_FIGURE_BEGIN begin;
    D2D1_BEZIER_SEGMENT b;
    size_t i, bezier_idx;
    D2D1_FIGURE_END end;
    D2D1_POINT_2F p;

    for (i = 0; i < figure->vertex_count; ++i)
    {
        if (figure->vertex_types[i] == D2D_VERTEX_TYPE_NONE)
            continue;

        p = figure->vertices[i];
        if (transform)
            d2d_point_transform(&p, transform, p.x, p.y);
        begin = figure->flags & D2D_FIGURE_FLAG_HOLLOW ? D2D1_FIGURE_BEGIN_HOLLOW : D2D1_FIGURE_BEGIN_FILLED;
        ID2D1SimplifiedGeometrySink_BeginFigure(sink, p, begin);
        type = figure->vertex_types[i];
        break;
    }

    for (bezier_idx = 0, ++i; i < figure->vertex_count; ++i)
    {
        enum d2d_vertex_type next_type;

        if ((next_type = figure->vertex_types[i]) == D2D_VERTEX_TYPE_NONE
                || d2d_vertex_type_is_split_bezier(next_type))
            continue;

        switch (type)
        {
            case D2D_VERTEX_TYPE_LINE:
                p = figure->vertices[i];
                if (transform)
                    d2d_point_transform(&p, transform, p.x, p.y);
                ID2D1SimplifiedGeometrySink_AddLines(sink, &p, 1);
                break;

            case D2D_VERTEX_TYPE_BEZIER:
                b.point1 = figure->original_bezier_controls[bezier_idx++];
                b.point2 = figure->original_bezier_controls[bezier_idx++];
                b.point3 = figure->vertices[i];
                if (transform)
                {
                    d2d_point_transform(&b.point1, transform, b.point1.x, b.point1.y);
                    d2d_point_transform(&b.point2, transform, b.point2.x, b.point2.y);
                    d2d_point_transform(&b.point3, transform, b.point3.x, b.point3.y);
                }

                if (option == D2D1_GEOMETRY_SIMPLIFICATION_OPTION_LINES)
                    d2d_geometry_flatten_cubic(sink, &p, &b, tolerance);
                else
                    ID2D1SimplifiedGeometrySink_AddBeziers(sink, &b, 1);
                p = b.point3;
                break;

            default:
                FIXME("Unhandled vertex type %#x.\n", type);
                p = figure->vertices[i];
                if (transform)
                    d2d_point_transform(&p, transform, p.x, p.y);
                ID2D1SimplifiedGeometrySink_AddLines(sink, &p, 1);
                break;
        }

        type = next_type;
    }

    end = figure->flags & D2D_FIGURE_FLAG_CLOSED ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN;
    ID2D1SimplifiedGeometrySink_EndFigure(sink, end);
}

static HRESULT STDMETHODCALLTYPE d2d_path_geometry_Simplify(ID2D1PathGeometry1 *iface,
        D2D1_GEOMETRY_SIMPLIFICATION_OPTION option, const D2D1_MATRIX_3X2_F *transform, float tolerance,
        ID2D1SimplifiedGeometrySink *sink)
{
    struct d2d_geometry *geometry = impl_from_ID2D1PathGeometry1(iface);
    size_t i;

    TRACE("iface %p, option %#x, transform %p, tolerance %.8e, sink %p.\n",
            iface, option, transform, tolerance, sink);

    ID2D1SimplifiedGeometrySink_SetFillMode(sink, geometry->u.path.fill_mode);
    for (i = 0; i < geometry->u.path.figure_count; ++i)
    {
        const struct d2d_figure *figure = &geometry->u.path.figures[i];

        d2d_figure_simplify(figure, option, transform, tolerance, sink);
    }

    return S_OK;
}

static HRESULT d2d_geometry_get_simplified(ID2D1Geometry *geometry, const D2D1_MATRIX_3X2_F *transform,
        float tolerance, ID2D1PathGeometry **ret)
{
    ID2D1PathGeometry *path_geometry = NULL;
    ID2D1GeometrySink *geometry_sink = NULL;
    ID2D1Factory *factory;
    HRESULT hr;

    *ret = NULL;

    ID2D1Geometry_GetFactory(geometry, &factory);

    hr = ID2D1Factory_CreatePathGeometry(factory, &path_geometry);
    if (SUCCEEDED(hr))
        hr = ID2D1PathGeometry_Open(path_geometry, &geometry_sink);
    if (SUCCEEDED(hr))
    {
        hr = ID2D1Geometry_Simplify(geometry, D2D1_GEOMETRY_SIMPLIFICATION_OPTION_LINES,
                transform, tolerance, (ID2D1SimplifiedGeometrySink *)geometry_sink);
    }
    if (SUCCEEDED(hr))
        hr = ID2D1GeometrySink_Close(geometry_sink);
    if (geometry_sink)
        ID2D1GeometrySink_Release(geometry_sink);

    if (SUCCEEDED(hr))
    {
        *ret = path_geometry;
        ID2D1PathGeometry_AddRef(*ret);
    }

    if (path_geometry)
        ID2D1PathGeometry_Release(path_geometry);
    ID2D1Factory_Release(factory);

    return hr;
}
/* Boolean geometry combination.
 *
 * Both operands are normalised into polygon sets first. ID2D1Geometry::Simplify()
 * with D2D1_GEOMETRY_SIMPLIFICATION_OPTION_LINES flattens curves to line segments
 * using the supplied tolerance and applies a transform on the way, and it is
 * implemented for every geometry type, so the code below only ever deals with
 * polygons. Two strategies are then available:
 *
 *   - When every contour on both sides is an axis-aligned rectangle, a scanline
 *     pass over the horizontal bands spanned by both operands computes all four
 *     combine modes exactly. This covers rectangles, transformed rectangles as
 *     long as the transform keeps them axis-aligned, and the multi-rectangle
 *     clip lists GUI toolkits build for partial repaints.
 *
 *   - Otherwise, for D2D1_COMBINE_MODE_INTERSECT with a convex operand, the other
 *     operand is clipped against it using the Sutherland-Hodgman algorithm. An
 *     affine transform maps a rectangle to a parallelogram, which is convex, so
 *     this covers clip masks under a rotating or skewing transform as well.
 *
 * The general boolean case - non-convex operands, or curves that need to be
 * preserved in the output rather than flattened - is not implemented. */

struct d2d_combine_contour
{
    D2D1_POINT_2F *points;
    size_t count;
    size_t size;
};

struct d2d_combine_shape
{
    struct d2d_combine_contour *contours;
    size_t count;
    size_t size;

    D2D1_FILL_MODE fill_mode;
    BOOL has_curves;
    BOOL failed;
};

struct d2d_combine_sink
{
    ID2D1SimplifiedGeometrySink ID2D1SimplifiedGeometrySink_iface;
    struct d2d_combine_shape *shape;
};

static void d2d_combine_shape_cleanup(struct d2d_combine_shape *shape)
{
    for (size_t i = 0; i < shape->count; ++i)
        free(shape->contours[i].points);
    free(shape->contours);
    memset(shape, 0, sizeof(*shape));
}

static struct d2d_combine_contour *d2d_combine_shape_add_contour(struct d2d_combine_shape *shape)
{
    struct d2d_combine_contour *contour;

    if (!d2d_array_reserve((void **)&shape->contours, &shape->size, shape->count + 1, sizeof(*shape->contours)))
    {
        shape->failed = TRUE;
        return NULL;
    }

    contour = &shape->contours[shape->count++];
    memset(contour, 0, sizeof(*contour));
    return contour;
}

static BOOL d2d_combine_contour_add_point(struct d2d_combine_contour *contour, const D2D1_POINT_2F *point)
{
    if (!d2d_array_reserve((void **)&contour->points, &contour->size, contour->count + 1, sizeof(*contour->points)))
        return FALSE;

    contour->points[contour->count++] = *point;
    return TRUE;
}

static inline struct d2d_combine_sink *impl_from_ID2D1SimplifiedGeometrySink(ID2D1SimplifiedGeometrySink *iface)
{
    return CONTAINING_RECORD(iface, struct d2d_combine_sink, ID2D1SimplifiedGeometrySink_iface);
}

static HRESULT STDMETHODCALLTYPE d2d_combine_sink_QueryInterface(ID2D1SimplifiedGeometrySink *iface,
        REFIID iid, void **out)
{
    if (IsEqualGUID(iid, &IID_ID2D1SimplifiedGeometrySink)
            || IsEqualGUID(iid, &IID_IUnknown))
    {
        ID2D1SimplifiedGeometrySink_AddRef(iface);
        *out = iface;
        return S_OK;
    }

    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE d2d_combine_sink_AddRef(ID2D1SimplifiedGeometrySink *iface)
{
    return 2;
}

static ULONG STDMETHODCALLTYPE d2d_combine_sink_Release(ID2D1SimplifiedGeometrySink *iface)
{
    return 1;
}

static void STDMETHODCALLTYPE d2d_combine_sink_SetFillMode(ID2D1SimplifiedGeometrySink *iface,
        D2D1_FILL_MODE mode)
{
    impl_from_ID2D1SimplifiedGeometrySink(iface)->shape->fill_mode = mode;
}

static void STDMETHODCALLTYPE d2d_combine_sink_SetSegmentFlags(ID2D1SimplifiedGeometrySink *iface,
        D2D1_PATH_SEGMENT flags)
{
}

static void STDMETHODCALLTYPE d2d_combine_sink_BeginFigure(ID2D1SimplifiedGeometrySink *iface,
        D2D1_POINT_2F start_point, D2D1_FIGURE_BEGIN figure_begin)
{
    struct d2d_combine_shape *shape = impl_from_ID2D1SimplifiedGeometrySink(iface)->shape;
    struct d2d_combine_contour *contour;

    /* Hollow figures do not contribute to the filled area. Add an empty contour
     * to keep EndFigure() and AddLines() in step, and drop it later. */
    if (!(contour = d2d_combine_shape_add_contour(shape)))
        return;
    if (figure_begin == D2D1_FIGURE_BEGIN_HOLLOW)
        return;

    if (!d2d_combine_contour_add_point(contour, &start_point))
        shape->failed = TRUE;
}

static void STDMETHODCALLTYPE d2d_combine_sink_AddLines(ID2D1SimplifiedGeometrySink *iface,
        const D2D1_POINT_2F *points, UINT32 count)
{
    struct d2d_combine_shape *shape = impl_from_ID2D1SimplifiedGeometrySink(iface)->shape;
    struct d2d_combine_contour *contour;

    if (!shape->count)
        return;
    contour = &shape->contours[shape->count - 1];
    if (!contour->count)
        return;

    for (UINT32 i = 0; i < count; ++i)
    {
        if (!d2d_combine_contour_add_point(contour, &points[i]))
        {
            shape->failed = TRUE;
            return;
        }
    }
}

static void STDMETHODCALLTYPE d2d_combine_sink_AddBeziers(ID2D1SimplifiedGeometrySink *iface,
        const D2D1_BEZIER_SEGMENT *beziers, UINT32 count)
{
    /* Simplify() was asked for lines only, so this should not happen. */
    impl_from_ID2D1SimplifiedGeometrySink(iface)->shape->has_curves = TRUE;
}

static void STDMETHODCALLTYPE d2d_combine_sink_EndFigure(ID2D1SimplifiedGeometrySink *iface,
        D2D1_FIGURE_END figure_end)
{
    struct d2d_combine_shape *shape = impl_from_ID2D1SimplifiedGeometrySink(iface)->shape;
    struct d2d_combine_contour *contour;

    if (!shape->count)
        return;
    contour = &shape->contours[shape->count - 1];

    /* Drop the repeated start point, and contours that enclose no area. */
    if (contour->count > 1 && !memcmp(&contour->points[0], &contour->points[contour->count - 1],
            sizeof(*contour->points)))
        --contour->count;

    if (contour->count < 3)
    {
        free(contour->points);
        --shape->count;
    }
}

static HRESULT STDMETHODCALLTYPE d2d_combine_sink_Close(ID2D1SimplifiedGeometrySink *iface)
{
    return S_OK;
}

static const struct ID2D1SimplifiedGeometrySinkVtbl d2d_combine_sink_vtbl =
{
    d2d_combine_sink_QueryInterface,
    d2d_combine_sink_AddRef,
    d2d_combine_sink_Release,
    d2d_combine_sink_SetFillMode,
    d2d_combine_sink_SetSegmentFlags,
    d2d_combine_sink_BeginFigure,
    d2d_combine_sink_AddLines,
    d2d_combine_sink_AddBeziers,
    d2d_combine_sink_EndFigure,
    d2d_combine_sink_Close,
};

static HRESULT d2d_combine_shape_init(struct d2d_combine_shape *shape, ID2D1Geometry *geometry,
        const D2D1_MATRIX_3X2_F *transform, float tolerance)
{
    struct d2d_combine_sink sink =
    {
        .ID2D1SimplifiedGeometrySink_iface.lpVtbl = &d2d_combine_sink_vtbl,
        .shape = shape,
    };
    HRESULT hr;

    memset(shape, 0, sizeof(*shape));
    /* Simplify() only emits SetFillMode() for path and rectangle geometries. */
    shape->fill_mode = D2D1_FILL_MODE_ALTERNATE;

    if (FAILED(hr = ID2D1Geometry_Simplify(geometry, D2D1_GEOMETRY_SIMPLIFICATION_OPTION_LINES,
            transform, tolerance, &sink.ID2D1SimplifiedGeometrySink_iface)))
        return hr;

    if (shape->failed)
        return E_OUTOFMEMORY;

    return S_OK;
}

/* A non-horizontal polygon edge, stored top-down together with the winding it
 * contributes when crossed left to right. Horizontal edges carry no winding
 * and are dropped; their endpoints still bound the sweep bands through the
 * edges that meet them. */
struct d2d_combine_edge
{
    D2D1_POINT_2F top, bottom;
    int winding;
    unsigned int side;
};

struct d2d_combine_edges
{
    struct d2d_combine_edge *edges;
    size_t count;
    size_t size;
};

static BOOL d2d_combine_edges_add_shape(struct d2d_combine_edges *edges,
        const struct d2d_combine_shape *shape, unsigned int side)
{
    for (size_t i = 0; i < shape->count; ++i)
    {
        const struct d2d_combine_contour *contour = &shape->contours[i];

        for (size_t j = 0, k = contour->count - 1; j < contour->count; k = j++)
        {
            const D2D1_POINT_2F *p0 = &contour->points[k], *p1 = &contour->points[j];
            struct d2d_combine_edge *edge;

            if (p0->y == p1->y)
                continue;

            if (!d2d_array_reserve((void **)&edges->edges, &edges->size,
                    edges->count + 1, sizeof(*edges->edges)))
                return FALSE;

            edge = &edges->edges[edges->count++];
            if (p0->y < p1->y)
            {
                edge->top = *p0;
                edge->bottom = *p1;
                edge->winding = 1;
            }
            else
            {
                edge->top = *p1;
                edge->bottom = *p0;
                edge->winding = -1;
            }
            edge->side = side;
        }
    }

    return TRUE;
}

/* Evaluating an edge at a band boundary has to be exact at the endpoints and
 * reproducible in between: the bands on either side of a boundary evaluate
 * the same edge at the same y, and have to arrive at the same point for the
 * outline tracing to chain their trapezoids back together. */
static double d2d_combine_edge_x_at(const struct d2d_combine_edge *edge, float y)
{
    double t;

    if (y == edge->top.y)
        return edge->top.x;
    if (y == edge->bottom.y)
        return edge->bottom.x;

    t = ((double)y - edge->top.y) / ((double)edge->bottom.y - edge->top.y);
    return edge->top.x + t * ((double)edge->bottom.x - edge->top.x);
}

/* An edge crossed by the scanline, with the winding it contributes. */
struct d2d_combine_event
{
    double x;
    const struct d2d_combine_edge *edge;
};

static int __cdecl d2d_combine_event_compare(const void *a, const void *b)
{
    const struct d2d_combine_event *p = a, *q = b;

    if (p->x < q->x)
        return -1;
    if (p->x > q->x)
        return 1;
    return 0;
}

static BOOL d2d_combine_inside(D2D1_FILL_MODE fill_mode, int winding, unsigned int crossings)
{
    if (fill_mode == D2D1_FILL_MODE_ALTERNATE)
        return crossings & 1;
    return winding != 0;
}

static BOOL d2d_combine_op(D2D1_COMBINE_MODE mode, BOOL a, BOOL b)
{
    switch (mode)
    {
        case D2D1_COMBINE_MODE_UNION:
            return a || b;
        case D2D1_COMBINE_MODE_INTERSECT:
            return a && b;
        case D2D1_COMBINE_MODE_XOR:
            return a != b;
        case D2D1_COMBINE_MODE_EXCLUDE:
            return a && !b;
        default:
            return FALSE;
    }
}

static int __cdecl d2d_combine_float_compare(const void *a, const void *b)
{
    const float *p = a, *q = b;

    if (*p < *q)
        return -1;
    if (*p > *q)
        return 1;
    return 0;
}

/* The output of the sweep: a trapezoid with horizontal top and bottom edges,
 * cut from one band. The source edges are kept so the outline tracing can
 * recognise segments of the same edge in adjacent bands as collinear. */
struct d2d_combine_trapezoid
{
    float top, bottom;
    float l0, r0;
    float l1, r1;
    size_t left, right;
};

/* Band boundaries: every edge endpoint y, plus the y of every edge-edge
 * crossing. Within the resulting bands no edge crosses another and every edge
 * that enters a band spans it completely, so sorting the edges once per band
 * is enough for a single pass to evaluate the combination exactly. */
static BOOL d2d_combine_edges_bands(const struct d2d_combine_edges *edges, float **out, size_t *out_count)
{
    size_t count = 0, size = 0;
    float *bands = NULL;

    *out = NULL;
    *out_count = 0;

    if (!d2d_array_reserve((void **)&bands, &size, 2 * edges->count, sizeof(*bands)))
        return FALSE;
    for (size_t i = 0; i < edges->count; ++i)
    {
        bands[count++] = edges->edges[i].top.y;
        bands[count++] = edges->edges[i].bottom.y;
    }

    for (size_t i = 0; i < edges->count; ++i)
    {
        const struct d2d_combine_edge *a = &edges->edges[i];
        double ax = (double)a->bottom.x - a->top.x, ay = (double)a->bottom.y - a->top.y;

        for (size_t j = i + 1; j < edges->count; ++j)
        {
            const struct d2d_combine_edge *b = &edges->edges[j];
            double bx = (double)b->bottom.x - b->top.x, by = (double)b->bottom.y - b->top.y;
            double denom = ax * by - ay * bx;
            double ex, ey, s, t;

            /* Parallel or collinear edges do not change the left-to-right
             * order, so they contribute no boundary. */
            if (denom == 0.0)
                continue;

            ex = (double)b->top.x - a->top.x;
            ey = (double)b->top.y - a->top.y;
            t = (ex * by - ey * bx) / denom;
            s = (ex * ay - ey * ax) / denom;
            if (t < 0.0 || t > 1.0 || s < 0.0 || s > 1.0)
                continue;

            if (!d2d_array_reserve((void **)&bands, &size, count + 1, sizeof(*bands)))
            {
                free(bands);
                return FALSE;
            }
            bands[count++] = a->top.y + t * ay;
        }
    }

    qsort(bands, count, sizeof(*bands), d2d_combine_float_compare);
    for (size_t i = 0, j = 0; i < count; ++i)
    {
        if (j && bands[j - 1] == bands[i])
            continue;
        bands[j++] = bands[i];
        *out_count = j;
    }

    *out = bands;
    return TRUE;
}

/* Combine the two operands by sweeping the horizontal bands their edges span.
 * Within a band the coverage of either operand only changes at an edge, and
 * the edges do not cross, so a single pass over the edges in their order at
 * the middle of the band yields the result exactly, as one trapezoid per
 * covered interval. */
static HRESULT d2d_combine_edges_op(const struct d2d_combine_edges *edges,
        D2D1_FILL_MODE fill_mode0, D2D1_FILL_MODE fill_mode1, D2D1_COMBINE_MODE mode,
        struct d2d_combine_trapezoid **out, size_t *out_count)
{
    struct d2d_combine_trapezoid *traps = NULL;
    struct d2d_combine_event *events = NULL;
    size_t traps_size = 0, count = 0;
    size_t band_count = 0;
    size_t events_size = 0;
    float *bands = NULL;
    HRESULT hr = S_OK;

    *out = NULL;
    *out_count = 0;

    if (!d2d_combine_edges_bands(edges, &bands, &band_count))
        return E_OUTOFMEMORY;

    if (!d2d_array_reserve((void **)&events, &events_size, edges->count, sizeof(*events)))
    {
        free(bands);
        return E_OUTOFMEMORY;
    }

    for (size_t band = 0; band + 1 < band_count; ++band)
    {
        float top = bands[band], bottom = bands[band + 1];
        const struct d2d_combine_edge *left = NULL;
        unsigned int crossings[2] = {0};
        BOOL inside[2] = {FALSE};
        int winding[2] = {0};
        size_t event_count = 0;

        if (!(bottom > top))
            continue;

        for (size_t i = 0; i < edges->count; ++i)
        {
            const struct d2d_combine_edge *edge = &edges->edges[i];

            if (edge->top.y > top || edge->bottom.y < bottom)
                continue;
            events[event_count].x = d2d_combine_edge_x_at(edge, top)
                    + d2d_combine_edge_x_at(edge, bottom);
            events[event_count++].edge = edge;
        }

        qsort(events, event_count, sizeof(*events), d2d_combine_event_compare);

        for (size_t i = 0; i < event_count; )
        {
            BOOL was_inside = d2d_combine_op(mode, inside[0], inside[1]);
            const struct d2d_combine_edge *last = NULL;
            double x = events[i].x;

            while (i < event_count && events[i].x == x)
            {
                const struct d2d_combine_edge *edge = events[i].edge;

                winding[edge->side] += edge->winding;
                ++crossings[edge->side];
                last = edge;
                ++i;
            }

            inside[0] = d2d_combine_inside(fill_mode0, winding[0], crossings[0]);
            inside[1] = d2d_combine_inside(fill_mode1, winding[1], crossings[1]);

            if (!was_inside && d2d_combine_op(mode, inside[0], inside[1]))
            {
                left = last;
            }
            else if (was_inside && !d2d_combine_op(mode, inside[0], inside[1]) && left)
            {
                struct d2d_combine_trapezoid t;

                t.top = top;
                t.bottom = bottom;
                t.l0 = d2d_combine_edge_x_at(left, top);
                t.l1 = d2d_combine_edge_x_at(left, bottom);
                t.r0 = d2d_combine_edge_x_at(last, top);
                t.r1 = d2d_combine_edge_x_at(last, bottom);
                t.left = left - edges->edges;
                t.right = last - edges->edges;

                if (t.l0 < t.r0 || t.l1 < t.r1)
                {
                    if (!d2d_array_reserve((void **)&traps, &traps_size, count + 1, sizeof(*traps)))
                    {
                        hr = E_OUTOFMEMORY;
                        goto done;
                    }
                    traps[count++] = t;
                }
            }
        }
    }

    *out = traps;
    *out_count = count;
    traps = NULL;

done:
    free(traps);
    free(events);
    free(bands);
    return hr;
}

/* Outline tracing over the trapezoids of the sweep.
 *
 * Writing one closed figure per trapezoid leaves interior edges in the result:
 * where two trapezoids meet along a band boundary, the shared edge is present
 * twice, and both the outline and any consumer that walks the figures see a
 * boundary that is not one. Cancelling those edges out turns the trapezoid
 * decomposition back into the outline of the combination, which is what a
 * boolean operation is supposed to produce.
 *
 * Every trapezoid contributes four directed edges, wound clockwise in a y-down
 * coordinate system. Trapezoids within one band are separated by uncovered
 * intervals, so only the horizontal edges along the band boundaries are ever
 * shared, and a shared interval is contributed once in each direction: summing
 * the directions over each elementary interval and keeping only the intervals
 * with a non-zero sum leaves exactly the boundary. The surviving edges are
 * then chained into closed contours. */
struct d2d_combine_span
{
    float pos;
    float a, b;
    int dir;
};

struct d2d_combine_outline_edge
{
    D2D1_POINT_2F p0, p1;
    size_t source;
    BOOL used;
};

static int __cdecl d2d_combine_span_compare(const void *a, const void *b)
{
    const struct d2d_combine_span *p = a, *q = b;

    if (p->pos != q->pos)
        return p->pos < q->pos ? -1 : 1;
    if (p->a != q->a)
        return p->a < q->a ? -1 : 1;
    return 0;
}

static BOOL d2d_combine_outline_add_edge(struct d2d_combine_outline_edge **edges, size_t *count,
        size_t *size, const D2D1_POINT_2F *p0, const D2D1_POINT_2F *p1, size_t source)
{
    if (!d2d_array_reserve((void **)edges, size, *count + 1, sizeof(**edges)))
        return FALSE;

    (*edges)[*count].p0 = *p0;
    (*edges)[*count].p1 = *p1;
    (*edges)[*count].source = source;
    (*edges)[(*count)++].used = FALSE;
    return TRUE;
}

/* Reduce the group of horizontal spans at each band boundary to the intervals
 * that are on the boundary, and emit those as directed edges. */
static BOOL d2d_combine_outline_trace_spans(struct d2d_combine_span *spans, size_t count,
        struct d2d_combine_outline_edge **edges, size_t *edge_count, size_t *edge_size)
{
    float *coords = NULL;
    size_t coords_size = 0;
    BOOL ret = FALSE;

    qsort(spans, count, sizeof(*spans), d2d_combine_span_compare);

    for (size_t i = 0; i < count; )
    {
        size_t group_end = i, coord_count = 0;
        float pos = spans[i].pos;

        while (group_end < count && spans[group_end].pos == pos)
            ++group_end;

        if (!d2d_array_reserve((void **)&coords, &coords_size, 2 * (group_end - i), sizeof(*coords)))
            goto done;
        for (size_t j = i; j < group_end; ++j)
        {
            coords[coord_count++] = spans[j].a;
            coords[coord_count++] = spans[j].b;
        }
        qsort(coords, coord_count, sizeof(*coords), d2d_combine_float_compare);

        for (size_t k = 0; k + 1 < coord_count; ++k)
        {
            float lo = coords[k], hi = coords[k + 1], mid;
            D2D1_POINT_2F p0, p1;
            int winding = 0;

            if (!(hi > lo))
                continue;
            mid = lo + (hi - lo) * 0.5f;

            for (size_t j = i; j < group_end; ++j)
            {
                if (spans[j].a <= mid && mid <= spans[j].b)
                    winding += spans[j].dir;
            }
            if (!winding)
                continue;

            /* A positive winding is a top edge, running right; a negative one
             * is a bottom edge, running left. */
            d2d_point_set(&p0, winding > 0 ? lo : hi, pos);
            d2d_point_set(&p1, winding > 0 ? hi : lo, pos);

            if (!d2d_combine_outline_add_edge(edges, edge_count, edge_size, &p0, &p1, SIZE_MAX))
                goto done;
        }

        i = group_end;
    }

    ret = TRUE;

done:
    free(coords);
    return ret;
}

/* Pick the continuation that turns as far clockwise as possible. At a point
 * where two parts of the boundary touch this keeps the outer contour connected
 * instead of cutting across the touch. Clockwise in a y-down system means a
 * positive cross product, and turning back is ranked below everything else. */
static size_t d2d_combine_outline_next(const struct d2d_combine_outline_edge *edges, size_t count,
        const struct d2d_combine_outline_edge *incoming)
{
    double dx = (double)incoming->p1.x - incoming->p0.x, dy = (double)incoming->p1.y - incoming->p0.y;
    const D2D1_POINT_2F *point = &incoming->p1;
    double best_angle = 0.0;
    size_t best = count;

    for (size_t i = 0; i < count; ++i)
    {
        double ex, ey, cross, dot, angle;

        if (edges[i].used || edges[i].p0.x != point->x || edges[i].p0.y != point->y)
            continue;

        ex = (double)edges[i].p1.x - edges[i].p0.x;
        ey = (double)edges[i].p1.y - edges[i].p0.y;
        cross = dx * ey - dy * ex;
        dot = dx * ex + dy * ey;
        if (cross == 0.0 && dot < 0.0)
            angle = -M_PI;
        else
            angle = atan2(cross, dot);

        if (best == count || angle > best_angle)
        {
            best_angle = angle;
            best = i;
        }
    }

    return best;
}

/* Whether two consecutive boundary edges continue the same straight line, so
 * that the vertex between them is redundant. Segments cut from the same sweep
 * edge are collinear by construction as long as they run the same way, and
 * horizontal segments compare by direction; oblique segments from different
 * sweep edges keep their vertex. */
static BOOL d2d_combine_outline_edge_continues(const struct d2d_combine_outline_edge *prev,
        const struct d2d_combine_outline_edge *next)
{
    if (prev->source != SIZE_MAX && prev->source == next->source)
        return (prev->p1.y > prev->p0.y) == (next->p1.y > next->p0.y);
    if (prev->p0.y == prev->p1.y && next->p0.y == next->p1.y)
        return (prev->p1.x > prev->p0.x) == (next->p1.x > next->p0.x);
    if (prev->p0.x == prev->p1.x && next->p0.x == next->p1.x)
        return (prev->p1.y > prev->p0.y) == (next->p1.y > next->p0.y);
    return FALSE;
}

/* Build the boundary of the trapezoid decomposition as closed contours.
 * Returns FALSE if the boundary could not be traced, in which case the caller
 * falls back to writing the trapezoids individually. Nothing is written to the
 * sink here, so that fallback stays safe. */
static BOOL d2d_combine_trapezoids_to_outline(const struct d2d_combine_trapezoid *traps, size_t count,
        struct d2d_combine_shape *out)
{
    struct d2d_combine_outline_edge *edges = NULL;
    size_t edge_count = 0, edge_size = 0;
    struct d2d_combine_span *spans = NULL;
    size_t span_count = 0, spans_size = 0;
    BOOL ret = FALSE;

    memset(out, 0, sizeof(*out));
    out->fill_mode = D2D1_FILL_MODE_WINDING;

    if (!count)
        return FALSE;

    if (!d2d_array_reserve((void **)&spans, &spans_size, 2 * count, sizeof(*spans)))
        goto done;

    for (size_t i = 0; i < count; ++i)
    {
        if (traps[i].l0 < traps[i].r0)
        {
            spans[span_count].pos = traps[i].top;
            spans[span_count].a = traps[i].l0;
            spans[span_count].b = traps[i].r0;
            spans[span_count++].dir = 1;
        }
        if (traps[i].l1 < traps[i].r1)
        {
            spans[span_count].pos = traps[i].bottom;
            spans[span_count].a = traps[i].l1;
            spans[span_count].b = traps[i].r1;
            spans[span_count++].dir = -1;
        }
    }
    if (!d2d_combine_outline_trace_spans(spans, span_count, &edges, &edge_count, &edge_size))
        goto done;

    /* The oblique edges are never shared - within a band, trapezoids are
     * separated by uncovered intervals - so they go in as they are: the right
     * edge runs down, the left edge runs up. */
    for (size_t i = 0; i < count; ++i)
    {
        D2D1_POINT_2F p0, p1;

        d2d_point_set(&p0, traps[i].r0, traps[i].top);
        d2d_point_set(&p1, traps[i].r1, traps[i].bottom);
        if (!d2d_combine_outline_add_edge(&edges, &edge_count, &edge_size, &p0, &p1, traps[i].right))
            goto done;

        d2d_point_set(&p0, traps[i].l1, traps[i].bottom);
        d2d_point_set(&p1, traps[i].l0, traps[i].top);
        if (!d2d_combine_outline_add_edge(&edges, &edge_count, &edge_size, &p0, &p1, traps[i].left))
            goto done;
    }

    for (size_t i = 0; i < edge_count; ++i)
    {
        struct d2d_combine_contour *contour;
        size_t next, prev, first;
        D2D1_POINT_2F start;

        if (edges[i].used)
            continue;

        if (!(contour = d2d_combine_shape_add_contour(out)))
            goto done;

        start = edges[i].p0;
        first = next = i;
        prev = edge_count;
        do
        {
            const struct d2d_combine_outline_edge *e = &edges[next];

            /* Skip the vertex when the edge continues the previous one, so
             * that the segments collapse back into full edges. */
            if ((prev >= edge_count || !d2d_combine_outline_edge_continues(&edges[prev], e))
                    && !d2d_combine_contour_add_point(contour, &e->p0))
                goto done;

            edges[next].used = TRUE;
            prev = next;

            if (e->p1.x == start.x && e->p1.y == start.y)
                break;

            next = d2d_combine_outline_next(edges, edge_count, e);
        } while (next < edge_count);

        /* An unclosed contour means the edges did not cancel out as expected;
         * do not use a partial result. */
        if (next >= edge_count || contour->count < 3)
            goto done;

        /* If the traversal started in the middle of a straight edge, the first
         * vertex continues the closing edge and is redundant. */
        if (contour->count > 3 && d2d_combine_outline_edge_continues(&edges[prev], &edges[first]))
        {
            memmove(contour->points, contour->points + 1, (contour->count - 1) * sizeof(*contour->points));
            --contour->count;
        }
    }

    ret = TRUE;

done:
    free(edges);
    free(spans);
    if (!ret)
        d2d_combine_shape_cleanup(out);
    return ret;
}

static void d2d_combine_write_trapezoids(ID2D1SimplifiedGeometrySink *sink,
        const struct d2d_combine_trapezoid *traps, size_t count)
{
    ID2D1SimplifiedGeometrySink_SetFillMode(sink, D2D1_FILL_MODE_WINDING);

    for (size_t i = 0; i < count; ++i)
    {
        D2D1_POINT_2F p[4];
        UINT32 n = 0;

        d2d_point_set(&p[n++], traps[i].l0, traps[i].top);
        if (traps[i].r0 > traps[i].l0)
            d2d_point_set(&p[n++], traps[i].r0, traps[i].top);
        d2d_point_set(&p[n++], traps[i].r1, traps[i].bottom);
        if (traps[i].l1 < traps[i].r1)
            d2d_point_set(&p[n++], traps[i].l1, traps[i].bottom);

        ID2D1SimplifiedGeometrySink_BeginFigure(sink, p[0], D2D1_FIGURE_BEGIN_FILLED);
        ID2D1SimplifiedGeometrySink_AddLines(sink, &p[1], n - 1);
        ID2D1SimplifiedGeometrySink_EndFigure(sink, D2D1_FIGURE_END_CLOSED);
    }
}

static void d2d_combine_write_shape(ID2D1SimplifiedGeometrySink *sink, const struct d2d_combine_shape *shape)
{
    ID2D1SimplifiedGeometrySink_SetFillMode(sink, shape->fill_mode);

    for (size_t i = 0; i < shape->count; ++i)
    {
        const struct d2d_combine_contour *contour = &shape->contours[i];

        ID2D1SimplifiedGeometrySink_BeginFigure(sink, contour->points[0], D2D1_FIGURE_BEGIN_FILLED);
        ID2D1SimplifiedGeometrySink_AddLines(sink, &contour->points[1], contour->count - 1);
        ID2D1SimplifiedGeometrySink_EndFigure(sink, D2D1_FIGURE_END_CLOSED);
    }
}

static HRESULT d2d_geometry_combine(ID2D1Geometry *geometry, ID2D1Geometry *geometry2,
        D2D1_COMBINE_MODE combine_mode, const D2D1_MATRIX_3X2_F *transform, float tolerance,
        ID2D1SimplifiedGeometrySink *sink)
{
    struct d2d_combine_trapezoid *traps = NULL;
    struct d2d_combine_shape shape1, shape2;
    struct d2d_combine_edges edges = {0};
    size_t trap_count = 0;
    HRESULT hr;

    if (!geometry2 || !sink)
        return E_INVALIDARG;

    if (combine_mode > D2D1_COMBINE_MODE_EXCLUDE)
        return E_INVALIDARG;

    if (FAILED(hr = d2d_combine_shape_init(&shape1, geometry, NULL, tolerance)))
        return hr;
    if (FAILED(hr = d2d_combine_shape_init(&shape2, geometry2, transform, tolerance)))
    {
        d2d_combine_shape_cleanup(&shape1);
        return hr;
    }

    if (shape1.has_curves || shape2.has_curves)
    {
        FIXME("Curves are not handled, ignoring.\n");
        hr = E_NOTIMPL;
        goto done;
    }

    if (!d2d_combine_edges_add_shape(&edges, &shape1, 0)
            || !d2d_combine_edges_add_shape(&edges, &shape2, 1))
    {
        hr = E_OUTOFMEMORY;
        goto done;
    }

    if (SUCCEEDED(hr = d2d_combine_edges_op(&edges, shape1.fill_mode, shape2.fill_mode,
            combine_mode, &traps, &trap_count)))
    {
        struct d2d_combine_shape outline;

        /* Prefer the outline over the individual trapezoids: the band
         * decomposition is an artefact of the algorithm, not a property of
         * the result, and interior edges have no business showing up in a
         * boolean operation's output. */
        if (d2d_combine_trapezoids_to_outline(traps, trap_count, &outline))
        {
            d2d_combine_write_shape(sink, &outline);
            d2d_combine_shape_cleanup(&outline);
        }
        else
        {
            d2d_combine_write_trapezoids(sink, traps, trap_count);
        }
        free(traps);
    }

done:
    free(edges.edges);
    d2d_combine_shape_cleanup(&shape1);
    d2d_combine_shape_cleanup(&shape2);
    return hr;
}

/* Passes a geometry's figures on to the caller's sink as they are, but
 * announces nonzero winding whatever the geometry's own fill mode is: for a
 * single figure that does not cross itself the two fill the same region, and
 * Outline() promises nonzero winding. */
struct d2d_outline_sink
{
    ID2D1SimplifiedGeometrySink ID2D1SimplifiedGeometrySink_iface;
    ID2D1SimplifiedGeometrySink *sink;
};

static inline struct d2d_outline_sink *impl_from_outline_sink(ID2D1SimplifiedGeometrySink *iface)
{
    return CONTAINING_RECORD(iface, struct d2d_outline_sink, ID2D1SimplifiedGeometrySink_iface);
}

static HRESULT STDMETHODCALLTYPE d2d_outline_sink_QueryInterface(ID2D1SimplifiedGeometrySink *iface,
        REFIID iid, void **out)
{
    if (IsEqualGUID(iid, &IID_ID2D1SimplifiedGeometrySink)
            || IsEqualGUID(iid, &IID_IUnknown))
    {
        ID2D1SimplifiedGeometrySink_AddRef(iface);
        *out = iface;
        return S_OK;
    }

    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE d2d_outline_sink_AddRef(ID2D1SimplifiedGeometrySink *iface)
{
    return 2;
}

static ULONG STDMETHODCALLTYPE d2d_outline_sink_Release(ID2D1SimplifiedGeometrySink *iface)
{
    return 1;
}

static void STDMETHODCALLTYPE d2d_outline_sink_SetFillMode(ID2D1SimplifiedGeometrySink *iface,
        D2D1_FILL_MODE mode)
{
    ID2D1SimplifiedGeometrySink_SetFillMode(impl_from_outline_sink(iface)->sink, D2D1_FILL_MODE_WINDING);
}

static void STDMETHODCALLTYPE d2d_outline_sink_SetSegmentFlags(ID2D1SimplifiedGeometrySink *iface,
        D2D1_PATH_SEGMENT flags)
{
    ID2D1SimplifiedGeometrySink_SetSegmentFlags(impl_from_outline_sink(iface)->sink, flags);
}

static void STDMETHODCALLTYPE d2d_outline_sink_BeginFigure(ID2D1SimplifiedGeometrySink *iface,
        D2D1_POINT_2F start_point, D2D1_FIGURE_BEGIN figure_begin)
{
    ID2D1SimplifiedGeometrySink_BeginFigure(impl_from_outline_sink(iface)->sink, start_point,
            D2D1_FIGURE_BEGIN_FILLED);
}

static void STDMETHODCALLTYPE d2d_outline_sink_AddLines(ID2D1SimplifiedGeometrySink *iface,
        const D2D1_POINT_2F *points, UINT32 count)
{
    ID2D1SimplifiedGeometrySink_AddLines(impl_from_outline_sink(iface)->sink, points, count);
}

static void STDMETHODCALLTYPE d2d_outline_sink_AddBeziers(ID2D1SimplifiedGeometrySink *iface,
        const D2D1_BEZIER_SEGMENT *beziers, UINT32 count)
{
    ID2D1SimplifiedGeometrySink_AddBeziers(impl_from_outline_sink(iface)->sink, beziers, count);
}

static void STDMETHODCALLTYPE d2d_outline_sink_EndFigure(ID2D1SimplifiedGeometrySink *iface,
        D2D1_FIGURE_END figure_end)
{
    ID2D1SimplifiedGeometrySink_EndFigure(impl_from_outline_sink(iface)->sink, D2D1_FIGURE_END_CLOSED);
}

static HRESULT STDMETHODCALLTYPE d2d_outline_sink_Close(ID2D1SimplifiedGeometrySink *iface)
{
    return S_OK;
}

static const struct ID2D1SimplifiedGeometrySinkVtbl d2d_outline_sink_vtbl =
{
    d2d_outline_sink_QueryInterface,
    d2d_outline_sink_AddRef,
    d2d_outline_sink_Release,
    d2d_outline_sink_SetFillMode,
    d2d_outline_sink_SetSegmentFlags,
    d2d_outline_sink_BeginFigure,
    d2d_outline_sink_AddLines,
    d2d_outline_sink_AddBeziers,
    d2d_outline_sink_EndFigure,
    d2d_outline_sink_Close,
};

static float d2d_outline_turn(const D2D1_POINT_2F *a, const D2D1_POINT_2F *b, const D2D1_POINT_2F *c)
{
    return (b->x - a->x) * (c->y - a->y) - (b->y - a->y) * (c->x - a->x);
}

/* A proper crossing of the segments ab and cd.  Touching at a point or
 * overlapping along a line does not count: a contour that touches itself
 * still encloses one region. */
static BOOL d2d_outline_segments_cross(const D2D1_POINT_2F *a, const D2D1_POINT_2F *b,
        const D2D1_POINT_2F *c, const D2D1_POINT_2F *d)
{
    float d1 = d2d_outline_turn(c, d, a), d2 = d2d_outline_turn(c, d, b);
    float d3 = d2d_outline_turn(a, b, c), d4 = d2d_outline_turn(a, b, d);

    return ((d1 > 0.0f && d2 < 0.0f) || (d1 < 0.0f && d2 > 0.0f))
            && ((d3 > 0.0f && d4 < 0.0f) || (d3 < 0.0f && d4 > 0.0f));
}

/* Does this closed contour cross itself?  One that turns the same way at
 * every vertex and comes round exactly once is convex and cannot; the same
 * turning over two revolutions is a star that overlaps itself.  Anything
 * else is tested edge against edge, up to a size where that stops being
 * cheap and the sweep is the better answer anyway. */
static BOOL d2d_outline_contour_is_simple(const struct d2d_combine_contour *contour)
{
    const D2D1_POINT_2F *p = contour->points;
    size_t n = contour->count, i, j;
    double turning = 0.0;
    BOOL convex = TRUE;
    int sign = 0;

    for (i = 0; i < n; ++i)
    {
        const D2D1_POINT_2F *a = &p[i], *b = &p[(i + 1) % n], *c = &p[(i + 2) % n];
        float cross = d2d_outline_turn(a, b, c);
        float dot = (b->x - a->x) * (c->x - b->x) + (b->y - a->y) * (c->y - b->y);

        turning += atan2(cross, dot);
        if (cross == 0.0f)
            continue;
        if (!sign)
            sign = cross > 0.0f ? 1 : -1;
        else if ((cross > 0.0f) != (sign > 0))
            convex = FALSE;
    }
    if (convex)
        return fabs(turning) < 3.0 * M_PI;

    if (n > 1024)
        return FALSE;
    for (i = 0; i < n; ++i)
    {
        for (j = i + 2; j < n; ++j)
        {
            if (i == 0 && j == n - 1)
                continue;   /* neighbours through the closing edge */
            if (d2d_outline_segments_cross(&p[i], &p[(i + 1) % n], &p[j], &p[(j + 1) % n]))
                return FALSE;
        }
    }
    return TRUE;
}

/* ID2D1Geometry::Outline(): the boundary of what the geometry fills, free of
 * self-intersections and with nonzero winding, covering the same region the
 * geometry covers under its own fill mode.
 *
 * A single figure that does not cross itself is its own outline, and goes on
 * with its curves intact: Windows keeps them too, and a wide stroke over the
 * flattened polygon shows every vertex of the flattening -- measured on the
 * 10 px frame Cubase draws around its splash, which left single transparent
 * pixels at the joins.
 *
 * Everything else is the boolean union of the geometry with nothing, so it
 * takes the sweep CombineWithGeometry() runs, with the geometry as the only
 * operand: the trapezoids the sweep leaves are exactly the filled region, and
 * tracing their outline cancels the interior edges.  A second, identical
 * operand would only put coincident edges into the sweep.  Curves come back
 * flattened to the tolerance there, which the contract allows.
 *
 * Cubase 15 draws the rounded corners of its start-up splash by clearing the
 * four corner squares and stroking the outline of a rounded-rectangle path it
 * builds itself, 10 px wide in the background colour; on E_NOTIMPL it skipped
 * that stroke and the corners stayed transparent (issue 335).  Measured over
 * a start-up: 103 calls, all on path geometries. */
static HRESULT d2d_geometry_outline(ID2D1Geometry *geometry, const D2D1_MATRIX_3X2_F *transform,
        float tolerance, ID2D1SimplifiedGeometrySink *sink)
{
    struct d2d_combine_trapezoid *traps = NULL;
    struct d2d_combine_edges edges = {0};
    struct d2d_combine_shape shape;
    size_t trap_count = 0;
    HRESULT hr;

    if (!sink)
        return E_INVALIDARG;

    if (FAILED(hr = d2d_combine_shape_init(&shape, geometry, transform, tolerance)))
        return hr;

    if (shape.count == 1 && d2d_outline_contour_is_simple(&shape.contours[0]))
    {
        struct d2d_outline_sink wrap =
        {
            .ID2D1SimplifiedGeometrySink_iface.lpVtbl = &d2d_outline_sink_vtbl,
            .sink = sink,
        };

        TRACE("Single simple figure, passing it on with its curves.\n");
        hr = ID2D1Geometry_Simplify(geometry, D2D1_GEOMETRY_SIMPLIFICATION_OPTION_CUBICS_AND_LINES,
                transform, tolerance, &wrap.ID2D1SimplifiedGeometrySink_iface);
        goto done;
    }

    if (shape.has_curves)
    {
        FIXME("Curves are not handled, ignoring.\n");
        hr = E_NOTIMPL;
        goto done;
    }

    if (!d2d_combine_edges_add_shape(&edges, &shape, 0))
    {
        hr = E_OUTOFMEMORY;
        goto done;
    }

    if (SUCCEEDED(hr = d2d_combine_edges_op(&edges, shape.fill_mode, D2D1_FILL_MODE_ALTERNATE,
            D2D1_COMBINE_MODE_UNION, &traps, &trap_count)))
    {
        struct d2d_combine_shape outline;

        if (d2d_combine_trapezoids_to_outline(traps, trap_count, &outline))
        {
            d2d_combine_write_shape(sink, &outline);
            d2d_combine_shape_cleanup(&outline);
        }
        else
        {
            d2d_combine_write_trapezoids(sink, traps, trap_count);
        }
        free(traps);
    }

done:
    free(edges.edges);
    d2d_combine_shape_cleanup(&shape);
    return hr;
}

static HRESULT d2d_geometry_tessellate(ID2D1Geometry *geometry, const D2D1_MATRIX_3X2_F *transform,
        float tolerance, ID2D1TessellationSink *sink)
{
    ID2D1PathGeometry *path_geometry;
    HRESULT hr;

    if (SUCCEEDED(hr = d2d_geometry_get_simplified(geometry, transform, tolerance, &path_geometry)))
    {
        struct d2d_geometry *path_impl = unsafe_impl_from_ID2D1Geometry((ID2D1Geometry *)path_geometry);
        const struct d2d_fill *fill = d2d_geometry_acquire_fill(path_impl, NULL);
        D2D1_TRIANGLE t;

        for (size_t i = 0; i < fill->face_count; ++i)
        {
            const struct d2d_face *face = &fill->faces[i];

            t.point1 = fill->vertices[face->v[0]];
            t.point2 = fill->vertices[face->v[1]];
            t.point3 = fill->vertices[face->v[2]];
            ID2D1TessellationSink_AddTriangles(sink, &t, 1);
        }

        d2d_geometry_release_fill(path_impl);
        ID2D1PathGeometry_Release(path_geometry);
    }

    return hr;
}

static float d2d_triangle_area(const D2D1_TRIANGLE *triangle)
{
    D2D1_POINT_2F point2, point3;

    /* Translate one vertex to origin */
    point2.x = triangle->point2.x - triangle->point1.x;
    point2.y = triangle->point2.y - triangle->point1.y;
    point3.x = triangle->point3.x - triangle->point1.x;
    point3.y = triangle->point3.y - triangle->point1.y;

    return 0.5f * fabsf(point2.x * point3.y - point3.x * point2.y);
}

static HRESULT d2d_geometry_compute_area(ID2D1Geometry *geometry, const D2D1_MATRIX_3X2_F *transform,
        float tolerance, float *ret)
{
    ID2D1PathGeometry *path_geometry;
    float area = 0.0f;
    HRESULT hr;

    if (SUCCEEDED(hr = d2d_geometry_get_simplified(geometry, transform, tolerance, &path_geometry)))
    {
        struct d2d_geometry *path_impl = unsafe_impl_from_ID2D1Geometry((ID2D1Geometry *)path_geometry);
        const struct d2d_fill *fill = d2d_geometry_acquire_fill(path_impl, NULL);
        D2D1_TRIANGLE t;

        for (size_t i = 0; i < fill->face_count; ++i)
        {
            const struct d2d_face *face = &fill->faces[i];

            t.point1 = fill->vertices[face->v[0]];
            t.point2 = fill->vertices[face->v[1]];
            t.point3 = fill->vertices[face->v[2]];
            area += d2d_triangle_area(&t);
        }

        *ret = area;

        d2d_geometry_release_fill(path_impl);
        ID2D1PathGeometry_Release(path_geometry);
    }

    return hr;
}

static HRESULT STDMETHODCALLTYPE d2d_path_geometry_Tessellate(ID2D1PathGeometry1 *iface,
        const D2D1_MATRIX_3X2_F *transform, float tolerance, ID2D1TessellationSink *sink)
{
    struct d2d_geometry *geometry = impl_from_ID2D1PathGeometry1(iface);

    TRACE("iface %p, transform %p, tolerance %.8e, sink %p.\n", iface, transform, tolerance, sink);

    return d2d_geometry_tessellate(&geometry->ID2D1Geometry_iface, transform, tolerance, sink);
}

static HRESULT STDMETHODCALLTYPE d2d_path_geometry_CombineWithGeometry(ID2D1PathGeometry1 *iface,
        ID2D1Geometry *geometry, D2D1_COMBINE_MODE combine_mode, const D2D1_MATRIX_3X2_F *transform,
        float tolerance, ID2D1SimplifiedGeometrySink *sink)
{
    struct d2d_geometry *g = impl_from_ID2D1PathGeometry1(iface);

    TRACE("iface %p, geometry %p, combine_mode %#x, transform %p, tolerance %.8e, sink %p.\n",
            iface, geometry, combine_mode, transform, tolerance, sink);

    return d2d_geometry_combine(&g->ID2D1Geometry_iface, geometry, combine_mode, transform,
            tolerance, sink);
}

static HRESULT STDMETHODCALLTYPE d2d_path_geometry_Outline(ID2D1PathGeometry1 *iface,
        const D2D1_MATRIX_3X2_F *transform, float tolerance, ID2D1SimplifiedGeometrySink *sink)
{
    struct d2d_geometry *geometry = impl_from_ID2D1PathGeometry1(iface);

    TRACE("iface %p, transform %p, tolerance %.8e, sink %p.\n", iface, transform, tolerance, sink);

    return d2d_geometry_outline(&geometry->ID2D1Geometry_iface, transform, tolerance, sink);
}

static HRESULT STDMETHODCALLTYPE d2d_path_geometry_ComputeArea(ID2D1PathGeometry1 *iface,
        const D2D1_MATRIX_3X2_F *transform, float tolerance, float *area)
{
    struct d2d_geometry *geometry = impl_from_ID2D1PathGeometry1(iface);

    TRACE("iface %p, transform %p, tolerance %.8e, area %p.\n", iface, transform, tolerance, area);

    return d2d_geometry_compute_area(&geometry->ID2D1Geometry_iface, transform, tolerance, area);
}

static HRESULT STDMETHODCALLTYPE d2d_path_geometry_ComputeLength(ID2D1PathGeometry1 *iface,
        const D2D1_MATRIX_3X2_F *transform, float tolerance, float *length)
{
    FIXME("iface %p, transform %p, tolerance %.8e, length %p stub!\n", iface, transform, tolerance, length);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d2d_path_geometry_ComputePointAtLength(ID2D1PathGeometry1 *iface, float length,
        const D2D1_MATRIX_3X2_F *transform, float tolerance, D2D1_POINT_2F *point, D2D1_POINT_2F *tangent)
{
    FIXME("iface %p, length %.8e, transform %p, tolerance %.8e, point %p, tangent %p stub!\n",
            iface, length, transform, tolerance, point, tangent);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d2d_path_geometry_Widen(ID2D1PathGeometry1 *iface, float stroke_width,
        ID2D1StrokeStyle *stroke_style, const D2D1_MATRIX_3X2_F *transform, float tolerance,
        ID2D1SimplifiedGeometrySink *sink)
{
    FIXME("iface %p, stroke_width %.8e, stroke_style %p, transform %p, tolerance %.8e, sink %p stub!\n",
            iface, stroke_width, stroke_style, transform, tolerance, sink);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d2d_path_geometry_Open(ID2D1PathGeometry1 *iface, ID2D1GeometrySink **sink)
{
    struct d2d_geometry *geometry = impl_from_ID2D1PathGeometry1(iface);

    TRACE("iface %p, sink %p.\n", iface, sink);

    if (geometry->u.path.state != D2D_GEOMETRY_STATE_INITIAL)
        return D2DERR_WRONG_STATE;

    *sink = &geometry->u.path.ID2D1GeometrySink_iface;
    ID2D1GeometrySink_AddRef(*sink);

    geometry->u.path.state = D2D_GEOMETRY_STATE_OPEN;

    return S_OK;
}

static inline void d2d_arc_transform(D2D1_ARC_SEGMENT *arc, const D2D1_MATRIX_3X2_F *transform)
{
    D2D1_MATRIX_3X2_F m = *transform;
    D2D_POINT_2F point;

    m._31 = 0.0f;
    m._32 = 0.0f;

    d2d_point_transform(&arc->point, transform, arc->point.x, arc->point.y);
    d2d_point_transform(&point, &m, arc->size.width, 0.0f);
    arc->size.width = d2d_point_length(&point);
    d2d_point_transform(&point, &m, 0.0f, arc->size.height);
    arc->size.height = d2d_point_length(&point);
}

static void d2d_path_geometry_transformed_stream(struct d2d_geometry *geometry,
        const D2D_MATRIX_3X2_F *transform, ID2D1GeometrySink *sink)
{
    unsigned int flags = 0;
    D2D1_POINT_2F point;

    for (size_t i = 0; i < geometry->u.path.figure_count; ++i)
    {
        const struct d2d_figure *figure = &geometry->u.path.figures[i];
        union
        {
            const struct d2d_segment *segment;
            const struct d2d_segment_beziers *beziers;
            const struct d2d_segment_quadratic_beziers *quad_beziers;
            const struct d2d_segment_lines *lines;
            const struct d2d_segment_arcs *arcs;
        } s = { (struct d2d_segment *)figure->segments.data };
        size_t size = 0;

        d2d_point_transform(&point, transform, figure->vertices[0].x, figure->vertices[0].y);
        ID2D1GeometrySink_BeginFigure(sink, point, figure->flags & D2D_FIGURE_FLAG_HOLLOW ?
                D2D1_FIGURE_BEGIN_HOLLOW : D2D1_FIGURE_BEGIN_FILLED);

        for (size_t j = 0; j < figure->segments.count; ++j)
        {
            if (flags != s.segment->flags)
            {
                ID2D1GeometrySink_SetSegmentFlags(sink, s.segment->flags);
                flags = s.segment->flags;
            }

            switch (s.segment->type)
            {
                case D2D_SEGMENT_TYPE_BEZIERS:
                    for (unsigned int k = 0; k < s.beziers->count; ++k)
                    {
                        D2D1_BEZIER_SEGMENT bezier_segment;
                        d2d_point_transform(&bezier_segment.point1, transform, s.beziers->segments[k].point1.x, s.beziers->segments[k].point1.y);
                        d2d_point_transform(&bezier_segment.point2, transform, s.beziers->segments[k].point2.x, s.beziers->segments[k].point2.y);
                        d2d_point_transform(&bezier_segment.point3, transform, s.beziers->segments[k].point3.x, s.beziers->segments[k].point3.y);
                        ID2D1GeometrySink_AddBeziers(sink, &bezier_segment, 1);
                    }
                    size = FIELD_OFFSET(struct d2d_segment_beziers, segments[s.beziers->count]);
                    break;
                case D2D_SEGMENT_TYPE_QUADRATIC_BEZIERS:
                    for (unsigned int k = 0; k < s.quad_beziers->count; ++k)
                    {
                        D2D1_QUADRATIC_BEZIER_SEGMENT bezier_segment;
                        d2d_point_transform(&bezier_segment.point1, transform, s.quad_beziers->segments[k].point1.x, s.quad_beziers->segments[k].point1.y);
                        d2d_point_transform(&bezier_segment.point2, transform, s.quad_beziers->segments[k].point2.x, s.quad_beziers->segments[k].point2.y);
                        ID2D1GeometrySink_AddQuadraticBeziers(sink, &bezier_segment, 1);
                    }
                    size = FIELD_OFFSET(struct d2d_segment_quadratic_beziers, segments[s.quad_beziers->count]);
                    break;
                case D2D_SEGMENT_TYPE_LINES:
                    for (unsigned int k = 0; k < s.lines->count; ++k)
                    {
                        d2d_point_transform(&point, transform, s.lines->points[k].x, s.lines->points[k].y);
                        ID2D1GeometrySink_AddLines(sink, &point, 1);
                    }
                    size = FIELD_OFFSET(struct d2d_segment_lines, points[s.lines->count]);
                    break;
                case D2D_SEGMENT_TYPE_ARCS:
                    for (unsigned int k = 0; k < s.arcs->count; ++k)
                    {
                        D2D1_ARC_SEGMENT arc = s.arcs->segments[k];

                        d2d_arc_transform(&arc, transform);
                        ID2D1GeometrySink_AddArc(sink, &arc);
                    }
                    size = FIELD_OFFSET(struct d2d_segment_arcs, segments[s.arcs->count]);
                    break;
                default:
                    ;
            }

            s.segment = (struct d2d_segment *)((uint8_t *)s.segment + size);
        }

        ID2D1GeometrySink_EndFigure(sink, figure->flags & D2D_FIGURE_FLAG_CLOSED ?
                D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
    }
}

static void d2d_path_geometry_stream(struct d2d_geometry *geometry, const D2D_MATRIX_3X2_F *transform,
        ID2D1GeometrySink *sink)
{
    unsigned int flags = 0;

    if (transform)
        return d2d_path_geometry_transformed_stream(geometry, transform, sink);

    for (size_t i = 0; i < geometry->u.path.figure_count; ++i)
    {
        const struct d2d_figure *figure = &geometry->u.path.figures[i];
        union
        {
            const struct d2d_segment *segment;
            const struct d2d_segment_beziers *beziers;
            const struct d2d_segment_quadratic_beziers *quad_beziers;
            const struct d2d_segment_lines *lines;
            const struct d2d_segment_arcs *arcs;
        } s = { (struct d2d_segment *)figure->segments.data };
        size_t size = 0;

        ID2D1GeometrySink_BeginFigure(sink, figure->vertices[0], figure->flags & D2D_FIGURE_FLAG_HOLLOW ?
                D2D1_FIGURE_BEGIN_HOLLOW : D2D1_FIGURE_BEGIN_FILLED);

        for (size_t j = 0; j < figure->segments.count; ++j)
        {
            if (flags != s.segment->flags)
            {
                ID2D1GeometrySink_SetSegmentFlags(sink, s.segment->flags);
                flags = s.segment->flags;
            }

            switch (s.segment->type)
            {
                case D2D_SEGMENT_TYPE_BEZIERS:
                    ID2D1GeometrySink_AddBeziers(sink, s.beziers->segments, s.beziers->count);
                    size = FIELD_OFFSET(struct d2d_segment_beziers, segments[s.beziers->count]);
                    break;
                case D2D_SEGMENT_TYPE_QUADRATIC_BEZIERS:
                    ID2D1GeometrySink_AddQuadraticBeziers(sink, s.quad_beziers->segments, s.quad_beziers->count);
                    size = FIELD_OFFSET(struct d2d_segment_quadratic_beziers, segments[s.quad_beziers->count]);
                    break;
                case D2D_SEGMENT_TYPE_LINES:
                    ID2D1GeometrySink_AddLines(sink, s.lines->points, s.lines->count);
                    size = FIELD_OFFSET(struct d2d_segment_lines, points[s.lines->count]);
                    break;
                case D2D_SEGMENT_TYPE_ARCS:
                    for (unsigned int k = 0; k < s.arcs->count; ++k)
                        ID2D1GeometrySink_AddArc(sink, &s.arcs->segments[k]);
                    size = FIELD_OFFSET(struct d2d_segment_arcs, segments[s.arcs->count]);
                    break;
                default:
                    ;
            }

            s.segment = (struct d2d_segment *)((uint8_t *)s.segment + size);
        }

        ID2D1GeometrySink_EndFigure(sink, figure->flags & D2D_FIGURE_FLAG_CLOSED ?
                D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
    }
}

static HRESULT STDMETHODCALLTYPE d2d_path_geometry_Stream(ID2D1PathGeometry1 *iface, ID2D1GeometrySink *sink)
{
    struct d2d_geometry *geometry = impl_from_ID2D1PathGeometry1(iface);

    TRACE("iface %p, sink %p.\n", iface, sink);

    if (geometry->u.path.state != D2D_GEOMETRY_STATE_CLOSED)
        return D2DERR_WRONG_STATE;

    d2d_path_geometry_stream(geometry, NULL, sink);

    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d2d_path_geometry_GetSegmentCount(ID2D1PathGeometry1 *iface, UINT32 *count)
{
    struct d2d_geometry *geometry = impl_from_ID2D1PathGeometry1(iface);

    TRACE("iface %p, count %p.\n", iface, count);

    if (geometry->u.path.state != D2D_GEOMETRY_STATE_CLOSED)
        return D2DERR_WRONG_STATE;

    *count = geometry->u.path.segment_count;

    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d2d_path_geometry_GetFigureCount(ID2D1PathGeometry1 *iface, UINT32 *count)
{
    struct d2d_geometry *geometry = impl_from_ID2D1PathGeometry1(iface);

    TRACE("iface %p, count %p.\n", iface, count);

    if (geometry->u.path.state != D2D_GEOMETRY_STATE_CLOSED)
        return D2DERR_WRONG_STATE;

    *count = geometry->u.path.figure_count;

    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d2d_path_geometry1_ComputePointAndSegmentAtLength(ID2D1PathGeometry1 *iface,
        float length, UINT32 start_segment, const D2D1_MATRIX_3X2_F *transform, float tolerance,
        D2D1_POINT_DESCRIPTION *point_desc)
{
    FIXME("iface %p, length %.8e, start_segment %u, transform %p, tolerance %.8e, point_desc %p.\n",
            iface, length, start_segment, transform, tolerance, point_desc);

    return E_NOTIMPL;
}

static const struct ID2D1PathGeometry1Vtbl d2d_path_geometry_vtbl =
{
    d2d_path_geometry_QueryInterface,
    d2d_path_geometry_AddRef,
    d2d_path_geometry_Release,
    d2d_path_geometry_GetFactory,
    d2d_path_geometry_GetBounds,
    d2d_path_geometry_GetWidenedBounds,
    d2d_path_geometry_StrokeContainsPoint,
    d2d_path_geometry_FillContainsPoint,
    d2d_path_geometry_CompareWithGeometry,
    d2d_path_geometry_Simplify,
    d2d_path_geometry_Tessellate,
    d2d_path_geometry_CombineWithGeometry,
    d2d_path_geometry_Outline,
    d2d_path_geometry_ComputeArea,
    d2d_path_geometry_ComputeLength,
    d2d_path_geometry_ComputePointAtLength,
    d2d_path_geometry_Widen,
    d2d_path_geometry_Open,
    d2d_path_geometry_Stream,
    d2d_path_geometry_GetSegmentCount,
    d2d_path_geometry_GetFigureCount,
    d2d_path_geometry1_ComputePointAndSegmentAtLength,
};

static const struct d2d_geometry_ops d2d_path_geometry_ops =
{
    .stream = d2d_path_geometry_stream,
};

void d2d_path_geometry_init(struct d2d_geometry *geometry, ID2D1Factory *factory)
{
    d2d_geometry_init(geometry, factory, &identity, (ID2D1GeometryVtbl *)&d2d_path_geometry_vtbl,
            &d2d_path_geometry_ops);
    geometry->u.path.ID2D1GeometrySink_iface.lpVtbl = &d2d_geometry_sink_vtbl;
    geometry->u.path.bounds.left = FLT_MAX;
    geometry->u.path.bounds.right = -FLT_MAX;
    geometry->u.path.bounds.top = FLT_MAX;
    geometry->u.path.bounds.bottom = -FLT_MAX;
}

static inline struct d2d_geometry *impl_from_ID2D1EllipseGeometry(ID2D1EllipseGeometry *iface)
{
    return CONTAINING_RECORD(iface, struct d2d_geometry, ID2D1Geometry_iface);
}

static HRESULT STDMETHODCALLTYPE d2d_ellipse_geometry_QueryInterface(ID2D1EllipseGeometry *iface,
        REFIID iid, void **out)
{
    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (IsEqualGUID(iid, &IID_ID2D1EllipseGeometry)
            || IsEqualGUID(iid, &IID_ID2D1Geometry)
            || IsEqualGUID(iid, &IID_ID2D1Resource)
            || IsEqualGUID(iid, &IID_IUnknown))
    {
        ID2D1EllipseGeometry_AddRef(iface);
        *out = iface;
        return S_OK;
    }

    WARN("%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid(iid));

    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE d2d_ellipse_geometry_AddRef(ID2D1EllipseGeometry *iface)
{
    struct d2d_geometry *geometry = impl_from_ID2D1EllipseGeometry(iface);
    ULONG refcount = InterlockedIncrement(&geometry->refcount);

    TRACE("%p increasing refcount to %lu.\n", iface, refcount);

    return refcount;
}

static ULONG STDMETHODCALLTYPE d2d_ellipse_geometry_Release(ID2D1EllipseGeometry *iface)
{
    struct d2d_geometry *geometry = impl_from_ID2D1EllipseGeometry(iface);
    ULONG refcount = InterlockedDecrement(&geometry->refcount);

    TRACE("%p decreasing refcount to %lu.\n", iface, refcount);

    if (!refcount)
    {
        d2d_geometry_cleanup(geometry);
        free(geometry);
    }

    return refcount;
}

static void STDMETHODCALLTYPE d2d_ellipse_geometry_GetFactory(ID2D1EllipseGeometry *iface, ID2D1Factory **factory)
{
    struct d2d_geometry *geometry = impl_from_ID2D1EllipseGeometry(iface);

    TRACE("iface %p, factory %p.\n", iface, factory);

    ID2D1Factory_AddRef(*factory = geometry->factory);
}

static HRESULT STDMETHODCALLTYPE d2d_ellipse_geometry_GetBounds(ID2D1EllipseGeometry *iface,
        const D2D1_MATRIX_3X2_F *transform, D2D1_RECT_F *bounds)
{
    FIXME("iface %p, transform %p, bounds %p stub!\n", iface, transform, bounds);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d2d_ellipse_geometry_GetWidenedBounds(ID2D1EllipseGeometry *iface,
        float stroke_width, ID2D1StrokeStyle *stroke_style, const D2D1_MATRIX_3X2_F *transform,
        float tolerance, D2D1_RECT_F *bounds)
{
    D2D1_RECT_F fill_bounds;
    HRESULT hr;

    TRACE("iface %p, stroke_width %.8e, stroke_style %p, transform %p, tolerance %.8e, bounds %p.\n",
            iface, stroke_width, stroke_style, transform, tolerance, bounds);

    if (tolerance <= 0.0f)
        tolerance = D2D1_DEFAULT_FLATTENING_TOLERANCE;

    if (FAILED(hr = ID2D1EllipseGeometry_GetBounds(iface, transform, &fill_bounds)))
        return hr;

    d2d_geometry_widen_bounds(&fill_bounds, stroke_width, stroke_style, bounds);

    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d2d_ellipse_geometry_StrokeContainsPoint(ID2D1EllipseGeometry *iface,
        D2D1_POINT_2F point, float stroke_width, ID2D1StrokeStyle *stroke_style, const D2D1_MATRIX_3X2_F *transform,
        float tolerance, BOOL *contains)
{
    FIXME("iface %p, point %s, stroke_width %.8e, stroke_style %p, transform %p, tolerance %.8e, contains %p stub!\n",
            iface, debug_d2d_point_2f(&point), stroke_width, stroke_style, transform, tolerance, contains);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d2d_ellipse_geometry_FillContainsPoint(ID2D1EllipseGeometry *iface,
        D2D1_POINT_2F point, const D2D1_MATRIX_3X2_F *transform, float tolerance, BOOL *contains)
{
    struct d2d_geometry *geometry = impl_from_ID2D1EllipseGeometry(iface);

    TRACE("iface %p, point %s, transform %p, tolerance %.8e, contains %p.\n",
            iface, debug_d2d_point_2f(&point), transform, tolerance, contains);

    return d2d_geometry_fill_contains_point(&geometry->ID2D1Geometry_iface, point, transform, tolerance, contains);
}

static HRESULT STDMETHODCALLTYPE d2d_ellipse_geometry_CompareWithGeometry(ID2D1EllipseGeometry *iface,
        ID2D1Geometry *geometry, const D2D1_MATRIX_3X2_F *transform, float tolerance, D2D1_GEOMETRY_RELATION *relation)
{
    FIXME("iface %p, geometry %p, transform %p, tolerance %.8e, relation %p stub!\n",
            iface, geometry, transform, tolerance, relation);

    return E_NOTIMPL;
}

static void d2d_ellipse_to_segments(const D2D1_ELLIPSE *ellipse, D2D1_POINT_2F *start_point,
        D2D1_BEZIER_SEGMENT *segments)
{
    const float coeff = 4.0f * (M_SQRT2 - 1.0f) / 3.0f;
    D2D1_MATRIX_3X2_F m;
    unsigned int i;

    /* Use four Bézier segments to approximate a unit circle.
       Endpoints tangents are tangential to the circle. Endpoints and the midpoint
       are lying on the circle. */

    d2d_point_set(start_point, -1.0f, 0.0f);

    d2d_point_set(&segments[0].point1, -1.0f, -coeff);
    d2d_point_set(&segments[0].point2, -coeff, -1.0f);
    d2d_point_set(&segments[0].point3, 0.0f, -1.0f);

    d2d_point_set(&segments[1].point1, coeff, -1.0f);
    d2d_point_set(&segments[1].point2, 1.0f, -coeff);
    d2d_point_set(&segments[1].point3, 1.0f, 0.0f);

    d2d_point_set(&segments[2].point1, 1.0f, coeff);
    d2d_point_set(&segments[2].point2, coeff, 1.0f);
    d2d_point_set(&segments[2].point3, 0.0f, 1.0f);

    d2d_point_set(&segments[3].point1, -coeff, 1.0f);
    d2d_point_set(&segments[3].point2, -1.0f, coeff);
    d2d_point_set(&segments[3].point3, start_point->x, start_point->y);

    m._11 = ellipse->radiusX;
    m._12 = 0.0f;
    m._21 = 0.0f;
    m._22 = ellipse->radiusY;
    m._31 = ellipse->point.x;
    m._32 = ellipse->point.y;

    d2d_point_transform(start_point, &m, start_point->x, start_point->y);
    for (i = 0; i < 4; ++i)
    {
        d2d_point_transform(&segments[i].point1, &m, segments[i].point1.x, segments[i].point1.y);
        d2d_point_transform(&segments[i].point2, &m, segments[i].point2.x, segments[i].point2.y);
        d2d_point_transform(&segments[i].point3, &m, segments[i].point3.x, segments[i].point3.y);
    }
}

static HRESULT STDMETHODCALLTYPE d2d_ellipse_geometry_Simplify(ID2D1EllipseGeometry *iface,
        D2D1_GEOMETRY_SIMPLIFICATION_OPTION option, const D2D1_MATRIX_3X2_F *transform, float tolerance,
        ID2D1SimplifiedGeometrySink *sink)
{
    struct d2d_geometry *geometry = impl_from_ID2D1EllipseGeometry(iface);
    struct d2d_figure figure = { 0 };
    D2D1_BEZIER_SEGMENT segments[4];
    D2D1_POINT_2F start_point;

    TRACE("iface %p, option %#x, transform %p, tolerance %.8e, sink %p.\n",
            iface, option, transform, tolerance, sink);

    d2d_ellipse_to_segments(&geometry->u.ellipse.ellipse, &start_point, segments);

    if (!d2d_figure_begin(&figure, start_point, D2D1_FIGURE_BEGIN_FILLED))
        return E_OUTOFMEMORY;
    if (!d2d_figure_add_beziers(&figure, segments, ARRAY_SIZE(segments)))
    {
        d2d_figure_cleanup(&figure);
        return E_OUTOFMEMORY;
    }
    d2d_figure_end(&figure, D2D1_FIGURE_END_CLOSED);

    d2d_figure_simplify(&figure, option, transform, tolerance, sink);
    d2d_figure_cleanup(&figure);

    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d2d_ellipse_geometry_Tessellate(ID2D1EllipseGeometry *iface,
        const D2D1_MATRIX_3X2_F *transform, float tolerance, ID2D1TessellationSink *sink)
{
    struct d2d_geometry *geometry = impl_from_ID2D1EllipseGeometry(iface);

    TRACE("iface %p, transform %p, tolerance %.8e, sink %p.\n", iface, transform, tolerance, sink);

    return d2d_geometry_tessellate(&geometry->ID2D1Geometry_iface, transform, tolerance, sink);
}

static HRESULT STDMETHODCALLTYPE d2d_ellipse_geometry_CombineWithGeometry(ID2D1EllipseGeometry *iface,
        ID2D1Geometry *geometry, D2D1_COMBINE_MODE combine_mode, const D2D1_MATRIX_3X2_F *transform,
        float tolerance, ID2D1SimplifiedGeometrySink *sink)
{
    struct d2d_geometry *g = impl_from_ID2D1EllipseGeometry(iface);

    TRACE("iface %p, geometry %p, combine_mode %#x, transform %p, tolerance %.8e, sink %p.\n",
            iface, geometry, combine_mode, transform, tolerance, sink);

    return d2d_geometry_combine(&g->ID2D1Geometry_iface, geometry, combine_mode, transform,
            tolerance, sink);
}

static HRESULT STDMETHODCALLTYPE d2d_ellipse_geometry_Outline(ID2D1EllipseGeometry *iface,
        const D2D1_MATRIX_3X2_F *transform, float tolerance, ID2D1SimplifiedGeometrySink *sink)
{
    struct d2d_geometry *geometry = impl_from_ID2D1EllipseGeometry(iface);

    TRACE("iface %p, transform %p, tolerance %.8e, sink %p.\n", iface, transform, tolerance, sink);

    return d2d_geometry_outline(&geometry->ID2D1Geometry_iface, transform, tolerance, sink);
}

static HRESULT STDMETHODCALLTYPE d2d_ellipse_geometry_ComputeArea(ID2D1EllipseGeometry *iface,
        const D2D1_MATRIX_3X2_F *transform, float tolerance, float *area)
{
    struct d2d_geometry *geometry = impl_from_ID2D1EllipseGeometry(iface);

    TRACE("iface %p, transform %p, tolerance %.8e, area %p.\n", iface, transform, tolerance, area);

    return d2d_geometry_compute_area(&geometry->ID2D1Geometry_iface, transform, tolerance, area);
}

static HRESULT STDMETHODCALLTYPE d2d_ellipse_geometry_ComputeLength(ID2D1EllipseGeometry *iface,
        const D2D1_MATRIX_3X2_F *transform, float tolerance, float *length)
{
    FIXME("iface %p, transform %p, tolerance %.8e, length %p stub!\n", iface, transform, tolerance, length);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d2d_ellipse_geometry_ComputePointAtLength(ID2D1EllipseGeometry *iface,
        float length, const D2D1_MATRIX_3X2_F *transform, float tolerance, D2D1_POINT_2F *point,
        D2D1_POINT_2F *tangent)
{
    FIXME("iface %p, length %.8e, transform %p, tolerance %.8e, point %p, tangent %p stub!\n",
            iface, length, transform, tolerance, point, tangent);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d2d_ellipse_geometry_Widen(ID2D1EllipseGeometry *iface, float stroke_width,
        ID2D1StrokeStyle *stroke_style, const D2D1_MATRIX_3X2_F *transform, float tolerance,
        ID2D1SimplifiedGeometrySink *sink)
{
    FIXME("iface %p, stroke_width %.8e, stroke_style %p, transform %p, tolerance %.8e, sink %p stub!\n",
            iface, stroke_width, stroke_style, transform, tolerance, sink);

    return E_NOTIMPL;
}

static void STDMETHODCALLTYPE d2d_ellipse_geometry_GetEllipse(ID2D1EllipseGeometry *iface, D2D1_ELLIPSE *ellipse)
{
    struct d2d_geometry *geometry = impl_from_ID2D1EllipseGeometry(iface);

    TRACE("iface %p, ellipse %p.\n", iface, ellipse);

    *ellipse = geometry->u.ellipse.ellipse;
}

static const struct ID2D1EllipseGeometryVtbl d2d_ellipse_geometry_vtbl =
{
    d2d_ellipse_geometry_QueryInterface,
    d2d_ellipse_geometry_AddRef,
    d2d_ellipse_geometry_Release,
    d2d_ellipse_geometry_GetFactory,
    d2d_ellipse_geometry_GetBounds,
    d2d_ellipse_geometry_GetWidenedBounds,
    d2d_ellipse_geometry_StrokeContainsPoint,
    d2d_ellipse_geometry_FillContainsPoint,
    d2d_ellipse_geometry_CompareWithGeometry,
    d2d_ellipse_geometry_Simplify,
    d2d_ellipse_geometry_Tessellate,
    d2d_ellipse_geometry_CombineWithGeometry,
    d2d_ellipse_geometry_Outline,
    d2d_ellipse_geometry_ComputeArea,
    d2d_ellipse_geometry_ComputeLength,
    d2d_ellipse_geometry_ComputePointAtLength,
    d2d_ellipse_geometry_Widen,
    d2d_ellipse_geometry_GetEllipse,
};

static void d2d_ellipse_geometry_stream(struct d2d_geometry *geometry, const D2D_MATRIX_3X2_F *transform,
        ID2D1GeometrySink *sink)
{
    const D2D1_ELLIPSE *e = &geometry->u.ellipse.ellipse;
    D2D1_POINT_2F start_point;
    D2D1_ARC_SEGMENT arcs[4];

    arcs[0].size.width = e->radiusX;
    arcs[0].size.height = e->radiusY;
    arcs[0].rotationAngle = 0.0f;
    arcs[0].sweepDirection = D2D1_SWEEP_DIRECTION_CLOCKWISE;
    arcs[0].arcSize = D2D1_ARC_SIZE_SMALL;
    arcs[1] = arcs[2] = arcs[3] = arcs[0];

    d2d_point_set(&start_point, e->point.x - e->radiusX, e->point.y);
    d2d_point_set(&arcs[0].point, e->point.x, e->point.y - e->radiusY);
    d2d_point_set(&arcs[1].point, e->point.x + e->radiusX, e->point.y);
    d2d_point_set(&arcs[2].point, e->point.x, e->point.y + e->radiusY);
    d2d_point_set(&arcs[3].point, start_point.x, start_point.y);

    if (transform)
    {
        d2d_point_transform(&start_point, transform, start_point.x, start_point.y);
        for (int i = 0; i < ARRAYSIZE(arcs); ++i)
            d2d_arc_transform(&arcs[i], transform);
    }

    ID2D1GeometrySink_BeginFigure(sink, start_point, D2D1_FIGURE_BEGIN_FILLED);

    for (int i = 0; i < ARRAYSIZE(arcs); ++i)
        ID2D1GeometrySink_AddArc(sink, &arcs[i]);

    ID2D1GeometrySink_EndFigure(sink, D2D1_FIGURE_END_CLOSED);
}

static const struct d2d_geometry_ops d2d_ellipse_geometry_ops =
{
    .stream = d2d_ellipse_geometry_stream,
};

HRESULT d2d_ellipse_geometry_init(struct d2d_geometry *geometry, ID2D1Factory *factory, const D2D1_ELLIPSE *ellipse)
{
    D2D1_POINT_2F *v, v1, v2, v3, v4;
    struct d2d_face *f;
    float l, r, t, b;

    d2d_geometry_init(geometry, factory, &identity, (ID2D1GeometryVtbl *)&d2d_ellipse_geometry_vtbl,
            &d2d_ellipse_geometry_ops);
    geometry->u.ellipse.ellipse = *ellipse;

    if (!(geometry->fill.vertices = malloc(4 * sizeof(*geometry->fill.vertices))))
        goto fail;
    if (!d2d_array_reserve((void **)&geometry->fill.faces,
            &geometry->fill.faces_size, 2, sizeof(*geometry->fill.faces)))
        goto fail;

    l = ellipse->point.x - ellipse->radiusX;
    r = ellipse->point.x + ellipse->radiusX;
    t = ellipse->point.y - ellipse->radiusY;
    b = ellipse->point.y + ellipse->radiusY;

    d2d_point_set(&v1, r, t);
    d2d_point_set(&v2, r, b);
    d2d_point_set(&v3, l, b);
    d2d_point_set(&v4, l, t);

    v = geometry->fill.vertices;
    d2d_point_set(&v[0], ellipse->point.x, t);
    d2d_point_set(&v[1], r, ellipse->point.y);
    d2d_point_set(&v[2], ellipse->point.x, b);
    d2d_point_set(&v[3], l, ellipse->point.y);
    geometry->fill.vertex_count = 4;

    f = geometry->fill.faces;
    d2d_face_set(&f[0], 0, 3, 2);
    d2d_face_set(&f[1], 0, 2, 1);
    geometry->fill.face_count = 2;

    if (!d2d_geometry_fill_add_arc_triangle(geometry, &v[0], &v1, &v[1]))
        goto fail;
    if (!d2d_geometry_fill_add_arc_triangle(geometry, &v[1], &v2, &v[2]))
        goto fail;
    if (!d2d_geometry_fill_add_arc_triangle(geometry, &v[2], &v3, &v[3]))
        goto fail;
    if (!d2d_geometry_fill_add_arc_triangle(geometry, &v[3], &v4, &v[0]))
        goto fail;

    if (!d2d_geometry_outline_add_arc_quadrant(geometry, &v[0], &v1, &v[1]))
        goto fail;
    if (!d2d_geometry_outline_add_arc_quadrant(geometry, &v[1], &v2, &v[2]))
        goto fail;
    if (!d2d_geometry_outline_add_arc_quadrant(geometry, &v[2], &v3, &v[3]))
        goto fail;
    if (!d2d_geometry_outline_add_arc_quadrant(geometry, &v[3], &v4, &v[0]))
        goto fail;

    return S_OK;

fail:
    d2d_geometry_cleanup(geometry);
    return E_OUTOFMEMORY;
}

static inline struct d2d_geometry *impl_from_ID2D1RectangleGeometry(ID2D1RectangleGeometry *iface)
{
    return CONTAINING_RECORD(iface, struct d2d_geometry, ID2D1Geometry_iface);
}

static HRESULT STDMETHODCALLTYPE d2d_rectangle_geometry_QueryInterface(ID2D1RectangleGeometry *iface,
        REFIID iid, void **out)
{
    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (IsEqualGUID(iid, &IID_ID2D1RectangleGeometry)
            || IsEqualGUID(iid, &IID_ID2D1Geometry)
            || IsEqualGUID(iid, &IID_ID2D1Resource)
            || IsEqualGUID(iid, &IID_IUnknown))
    {
        ID2D1RectangleGeometry_AddRef(iface);
        *out = iface;
        return S_OK;
    }

    WARN("%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid(iid));

    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE d2d_rectangle_geometry_AddRef(ID2D1RectangleGeometry *iface)
{
    struct d2d_geometry *geometry = impl_from_ID2D1RectangleGeometry(iface);
    ULONG refcount = InterlockedIncrement(&geometry->refcount);

    TRACE("%p increasing refcount to %lu.\n", iface, refcount);

    return refcount;
}

static ULONG STDMETHODCALLTYPE d2d_rectangle_geometry_Release(ID2D1RectangleGeometry *iface)
{
    struct d2d_geometry *geometry = impl_from_ID2D1RectangleGeometry(iface);
    ULONG refcount = InterlockedDecrement(&geometry->refcount);

    TRACE("%p decreasing refcount to %lu.\n", iface, refcount);

    if (!refcount)
    {
        d2d_geometry_cleanup(geometry);
        free(geometry);
    }

    return refcount;
}

static void STDMETHODCALLTYPE d2d_rectangle_geometry_GetFactory(ID2D1RectangleGeometry *iface, ID2D1Factory **factory)
{
    struct d2d_geometry *geometry = impl_from_ID2D1RectangleGeometry(iface);

    TRACE("iface %p, factory %p.\n", iface, factory);

    ID2D1Factory_AddRef(*factory = geometry->factory);
}

static HRESULT STDMETHODCALLTYPE d2d_rectangle_geometry_GetBounds(ID2D1RectangleGeometry *iface,
        const D2D1_MATRIX_3X2_F *transform, D2D1_RECT_F *bounds)
{
    struct d2d_geometry *geometry = impl_from_ID2D1RectangleGeometry(iface);
    D2D1_RECT_F *rect;
    D2D1_POINT_2F p;

    TRACE("iface %p, transform %p, bounds %p.\n", iface, transform, bounds);

    rect = &geometry->u.rectangle.rect;
    if (!transform)
    {
        *bounds = *rect;
        return S_OK;
    }

    bounds->left = FLT_MAX;
    bounds->top = FLT_MAX;
    bounds->right = -FLT_MAX;
    bounds->bottom = -FLT_MAX;

    d2d_point_transform(&p, transform, rect->left, rect->top);
    d2d_rect_expand(bounds, &p);
    d2d_point_transform(&p, transform, rect->left, rect->bottom);
    d2d_rect_expand(bounds, &p);
    d2d_point_transform(&p, transform, rect->right, rect->bottom);
    d2d_rect_expand(bounds, &p);
    d2d_point_transform(&p, transform, rect->right, rect->top);
    d2d_rect_expand(bounds, &p);

    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d2d_rectangle_geometry_GetWidenedBounds(ID2D1RectangleGeometry *iface,
        float stroke_width, ID2D1StrokeStyle *stroke_style, const D2D1_MATRIX_3X2_F *transform,
        float tolerance, D2D1_RECT_F *bounds)
{
    D2D1_RECT_F fill_bounds;
    HRESULT hr;

    TRACE("iface %p, stroke_width %.8e, stroke_style %p, transform %p, tolerance %.8e, bounds %p.\n",
            iface, stroke_width, stroke_style, transform, tolerance, bounds);

    if (tolerance <= 0.0f)
        tolerance = D2D1_DEFAULT_FLATTENING_TOLERANCE;

    if (FAILED(hr = ID2D1RectangleGeometry_GetBounds(iface, transform, &fill_bounds)))
        return hr;

    d2d_geometry_widen_bounds(&fill_bounds, stroke_width, stroke_style, bounds);

    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d2d_rectangle_geometry_StrokeContainsPoint(ID2D1RectangleGeometry *iface,
        D2D1_POINT_2F point, float stroke_width, ID2D1StrokeStyle *stroke_style, const D2D1_MATRIX_3X2_F *transform,
        float tolerance, BOOL *contains)
{
    const struct d2d_geometry *geometry = impl_from_ID2D1RectangleGeometry(iface);
    const D2D1_RECT_F *rect = &geometry->u.rectangle.rect;
    unsigned int i;
    struct
    {
        D2D1_POINT_2F s, e;
    }
    segments[4];

    TRACE("iface %p, point %s, stroke_width %.8e, stroke_style %p, transform %p, tolerance %.8e, contains %p.\n",
            iface, debug_d2d_point_2f(&point), stroke_width, stroke_style, transform, tolerance, contains);

    if (stroke_style)
        FIXME("Ignoring stroke style %p.\n", stroke_style);

    tolerance = fabsf(tolerance);

    if (!transform)
    {
        D2D1_POINT_2F d, s;

        s.x = rect->right - rect->left;
        s.y = rect->bottom - rect->top;
        d.x = fabsf((rect->right + rect->left) * 0.5f - point.x);
        d.y = fabsf((rect->bottom + rect->top) * 0.5f - point.y);

        /* Inside test. */
        if (d.x <= (s.x - stroke_width) * 0.5f - tolerance && d.y <= (s.y - stroke_width) * 0.5f - tolerance)
        {
            *contains = FALSE;
            return S_OK;
        }

        if (tolerance == 0.0f)
        {
            *contains = d.x < (s.x + stroke_width) * 0.5f && d.y < (s.y + stroke_width) * 0.5f;
        }
        else
        {
            d.x = max(d.x - (s.x + stroke_width) * 0.5f, 0.0f);
            d.y = max(d.y - (s.y + stroke_width) * 0.5f, 0.0f);

            *contains = d2d_point_dot(&d, &d) < tolerance * tolerance;
        }

        return S_OK;
    }

    stroke_width *= 0.5f;

    d2d_point_set(&segments[0].s, rect->left - stroke_width, rect->bottom);
    d2d_point_set(&segments[0].e, rect->right + stroke_width, rect->bottom);
    d2d_point_set(&segments[1].s, rect->right, rect->bottom + stroke_width);
    d2d_point_set(&segments[1].e, rect->right, rect->top - stroke_width);
    d2d_point_set(&segments[2].s, rect->right + stroke_width, rect->top);
    d2d_point_set(&segments[2].e, rect->left - stroke_width, rect->top);
    d2d_point_set(&segments[3].s, rect->left, rect->top - stroke_width);
    d2d_point_set(&segments[3].e, rect->left, rect->bottom + stroke_width);

    *contains = FALSE;
    for (i = 0; i < ARRAY_SIZE(segments); ++i)
    {
        if (d2d_point_on_line_segment(&point, &segments[i].s, &segments[i].e, transform, stroke_width, tolerance))
        {
            *contains = TRUE;
            break;
        }
    }

    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d2d_rectangle_geometry_FillContainsPoint(ID2D1RectangleGeometry *iface,
        D2D1_POINT_2F point, const D2D1_MATRIX_3X2_F *transform, float tolerance, BOOL *contains)
{
    struct d2d_geometry *geometry = impl_from_ID2D1RectangleGeometry(iface);
    D2D1_RECT_F *rect = &geometry->u.rectangle.rect;
    float dx, dy;

    TRACE("iface %p, point %s, transform %p, tolerance %.8e, contains %p.\n",
            iface, debug_d2d_point_2f(&point), transform, tolerance, contains);

    if (transform)
        return d2d_geometry_fill_contains_point(&geometry->ID2D1Geometry_iface, point, transform, tolerance, contains);

    if (d2d_contains_point_is_nan(&point, NULL))
        return D2DERR_BAD_NUMBER;

    if (!(tolerance > 0.0f))
        tolerance = D2D1_DEFAULT_FLATTENING_TOLERANCE;

    dx = max(fabsf((rect->right  + rect->left) / 2.0f - point.x) - fabsf(rect->right  - rect->left) / 2.0f, 0.0f);
    dy = max(fabsf((rect->bottom + rect->top)  / 2.0f - point.y) - fabsf(rect->bottom - rect->top)  / 2.0f, 0.0f);

    *contains = tolerance * tolerance > (dx * dx + dy * dy);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d2d_rectangle_geometry_CompareWithGeometry(ID2D1RectangleGeometry *iface,
        ID2D1Geometry *geometry, const D2D1_MATRIX_3X2_F *transform, float tolerance, D2D1_GEOMETRY_RELATION *relation)
{
    FIXME("iface %p, geometry %p, transform %p, tolerance %.8e, relation %p stub!\n",
            iface, geometry, transform, tolerance, relation);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d2d_rectangle_geometry_Simplify(ID2D1RectangleGeometry *iface,
        D2D1_GEOMETRY_SIMPLIFICATION_OPTION option, const D2D1_MATRIX_3X2_F *transform, float tolerance,
        ID2D1SimplifiedGeometrySink *sink)
{
    struct d2d_geometry *geometry = impl_from_ID2D1RectangleGeometry(iface);
    D2D1_RECT_F *rect = &geometry->u.rectangle.rect;
    D2D1_POINT_2F p[4];
    unsigned int i;

    TRACE("iface %p, option %#x, transform %p, tolerance %.8e, sink %p.\n",
            iface, option, transform, tolerance, sink);

    d2d_point_set(&p[0], rect->left, rect->top);
    d2d_point_set(&p[1], rect->right, rect->top);
    d2d_point_set(&p[2], rect->right, rect->bottom);
    d2d_point_set(&p[3], rect->left, rect->bottom);

    if (transform)
    {
        for (i = 0; i < ARRAY_SIZE(p); ++i)
        {
            d2d_point_transform(&p[i], transform, p[i].x, p[i].y);
        }
    }

    ID2D1SimplifiedGeometrySink_SetFillMode(sink, D2D1_FILL_MODE_ALTERNATE);
    ID2D1SimplifiedGeometrySink_BeginFigure(sink, p[0], D2D1_FIGURE_BEGIN_FILLED);
    ID2D1SimplifiedGeometrySink_AddLines(sink, &p[1], 3);
    ID2D1SimplifiedGeometrySink_EndFigure(sink, D2D1_FIGURE_END_CLOSED);

    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d2d_rectangle_geometry_Tessellate(ID2D1RectangleGeometry *iface,
        const D2D1_MATRIX_3X2_F *transform, float tolerance, ID2D1TessellationSink *sink)
{
    struct d2d_geometry *geometry = impl_from_ID2D1RectangleGeometry(iface);

    TRACE("iface %p, transform %p, tolerance %.8e, sink %p.\n", iface, transform, tolerance, sink);

    return d2d_geometry_tessellate(&geometry->ID2D1Geometry_iface, transform, tolerance, sink);
}

static HRESULT STDMETHODCALLTYPE d2d_rectangle_geometry_CombineWithGeometry(ID2D1RectangleGeometry *iface,
        ID2D1Geometry *geometry, D2D1_COMBINE_MODE combine_mode, const D2D1_MATRIX_3X2_F *transform,
        float tolerance, ID2D1SimplifiedGeometrySink *sink)
{
    struct d2d_geometry *g = impl_from_ID2D1RectangleGeometry(iface);

    TRACE("iface %p, geometry %p, combine_mode %#x, transform %p, tolerance %.8e, sink %p.\n",
            iface, geometry, combine_mode, transform, tolerance, sink);

    return d2d_geometry_combine(&g->ID2D1Geometry_iface, geometry, combine_mode, transform,
            tolerance, sink);
}

static HRESULT STDMETHODCALLTYPE d2d_rectangle_geometry_Outline(ID2D1RectangleGeometry *iface,
        const D2D1_MATRIX_3X2_F *transform, float tolerance, ID2D1SimplifiedGeometrySink *sink)
{
    struct d2d_geometry *geometry = impl_from_ID2D1RectangleGeometry(iface);

    TRACE("iface %p, transform %p, tolerance %.8e, sink %p.\n", iface, transform, tolerance, sink);

    return d2d_geometry_outline(&geometry->ID2D1Geometry_iface, transform, tolerance, sink);
}

static HRESULT STDMETHODCALLTYPE d2d_rectangle_geometry_ComputeArea(ID2D1RectangleGeometry *iface,
        const D2D1_MATRIX_3X2_F *transform, float tolerance, float *area)
{
    struct d2d_geometry *geometry = impl_from_ID2D1RectangleGeometry(iface);
    const D2D_RECT_F *rect = &geometry->u.rectangle.rect;
    D2D1_TRIANGLE triangle;
    D2D1_MATRIX_3X2_F m;

    TRACE("iface %p, transform %p, tolerance %.8e, area %p.\n", iface, transform, tolerance, area);

    if (transform)
    {
        m = *transform;
        m._31 = m._32 = 0.0f;

        d2d_point_transform(&triangle.point1, &m, rect->left, rect->bottom);
        d2d_point_transform(&triangle.point2, &m, rect->left, rect->top);
        d2d_point_transform(&triangle.point3, &m, rect->right, rect->top);

        *area = 2 * d2d_triangle_area(&triangle);
    }
    else
    {
        *area = fabsf((rect->right - rect->left) * (rect->bottom - rect->top));
    }

    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d2d_rectangle_geometry_ComputeLength(ID2D1RectangleGeometry *iface,
        const D2D1_MATRIX_3X2_F *transform, float tolerance, float *length)
{
    FIXME("iface %p, transform %p, tolerance %.8e, length %p stub!\n", iface, transform, tolerance, length);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d2d_rectangle_geometry_ComputePointAtLength(ID2D1RectangleGeometry *iface,
        float length, const D2D1_MATRIX_3X2_F *transform, float tolerance, D2D1_POINT_2F *point,
        D2D1_POINT_2F *tangent)
{
    FIXME("iface %p, length %.8e, transform %p, tolerance %.8e, point %p, tangent %p stub!\n",
            iface, length, transform, tolerance, point, tangent);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d2d_rectangle_geometry_Widen(ID2D1RectangleGeometry *iface, float stroke_width,
        ID2D1StrokeStyle *stroke_style, const D2D1_MATRIX_3X2_F *transform, float tolerance,
        ID2D1SimplifiedGeometrySink *sink)
{
    FIXME("iface %p, stroke_width %.8e, stroke_style %p, transform %p, tolerance %.8e, sink %p stub!\n",
            iface, stroke_width, stroke_style, transform, tolerance, sink);

    return E_NOTIMPL;
}

static void STDMETHODCALLTYPE d2d_rectangle_geometry_GetRect(ID2D1RectangleGeometry *iface, D2D1_RECT_F *rect)
{
    struct d2d_geometry *geometry = impl_from_ID2D1RectangleGeometry(iface);

    TRACE("iface %p, rect %p.\n", iface, rect);

    *rect = geometry->u.rectangle.rect;
}

static const struct ID2D1RectangleGeometryVtbl d2d_rectangle_geometry_vtbl =
{
    d2d_rectangle_geometry_QueryInterface,
    d2d_rectangle_geometry_AddRef,
    d2d_rectangle_geometry_Release,
    d2d_rectangle_geometry_GetFactory,
    d2d_rectangle_geometry_GetBounds,
    d2d_rectangle_geometry_GetWidenedBounds,
    d2d_rectangle_geometry_StrokeContainsPoint,
    d2d_rectangle_geometry_FillContainsPoint,
    d2d_rectangle_geometry_CompareWithGeometry,
    d2d_rectangle_geometry_Simplify,
    d2d_rectangle_geometry_Tessellate,
    d2d_rectangle_geometry_CombineWithGeometry,
    d2d_rectangle_geometry_Outline,
    d2d_rectangle_geometry_ComputeArea,
    d2d_rectangle_geometry_ComputeLength,
    d2d_rectangle_geometry_ComputePointAtLength,
    d2d_rectangle_geometry_Widen,
    d2d_rectangle_geometry_GetRect,
};

static void d2d_rectangle_stream(const D2D1_RECT_F *rect, const D2D1_MATRIX_3X2_F *transform,
        ID2D1GeometrySink *sink)
{
    D2D1_POINT_2F p[4];
    unsigned int i;

    d2d_point_set(&p[0], rect->left, rect->top);
    d2d_point_set(&p[1], rect->right, rect->top);
    d2d_point_set(&p[2], rect->right, rect->bottom);
    d2d_point_set(&p[3], rect->left, rect->bottom);

    if (transform)
    {
        for (i = 0; i < ARRAY_SIZE(p); ++i)
        {
            d2d_point_transform(&p[i], transform, p[i].x, p[i].y);
        }
    }

    ID2D1GeometrySink_BeginFigure(sink, p[0], D2D1_FIGURE_BEGIN_FILLED);
    ID2D1GeometrySink_AddLines(sink, &p[1], 3);
    ID2D1GeometrySink_EndFigure(sink, D2D1_FIGURE_END_CLOSED);
}

static void d2d_rectangle_geometry_stream(struct d2d_geometry *geometry,
        const D2D_MATRIX_3X2_F *transform, ID2D1GeometrySink *sink)
{
    d2d_rectangle_stream(&geometry->u.rectangle.rect, transform, sink);
}

static const struct d2d_geometry_ops d2d_rectangle_geometry_ops =
{
    .stream = d2d_rectangle_geometry_stream,
};

HRESULT d2d_rectangle_geometry_init(struct d2d_geometry *geometry, ID2D1Factory *factory, const D2D1_RECT_F *rect)
{
    struct d2d_face *f;
    D2D1_POINT_2F *v;
    float l, r, t, b;

    static const D2D1_POINT_2F prev[] =
    {
        { 1.0f,  0.0f},
        { 0.0f, -1.0f},
        {-1.0f,  0.0f},
        { 0.0f,  1.0f},
    };
    static const D2D1_POINT_2F next[] =
    {
        { 0.0f,  1.0f},
        { 1.0f,  0.0f},
        { 0.0f, -1.0f},
        {-1.0f,  0.0f},
    };

    d2d_geometry_init(geometry, factory, &identity, (ID2D1GeometryVtbl *)&d2d_rectangle_geometry_vtbl,
            &d2d_rectangle_geometry_ops);
    geometry->u.rectangle.rect = *rect;

    if (!(geometry->fill.vertices = malloc(4 * sizeof(*geometry->fill.vertices))))
        goto fail;
    if (!d2d_array_reserve((void **)&geometry->fill.faces,
            &geometry->fill.faces_size, 2, sizeof(*geometry->fill.faces)))
        goto fail;

    l = min(rect->left, rect->right);
    r = max(rect->left, rect->right);
    t = min(rect->top, rect->bottom);
    b = max(rect->top, rect->bottom);

    v = geometry->fill.vertices;
    d2d_point_set(&v[0], l, t);
    d2d_point_set(&v[1], l, b);
    d2d_point_set(&v[2], r, b);
    d2d_point_set(&v[3], r, t);
    geometry->fill.vertex_count = 4;

    f = geometry->fill.faces;
    d2d_face_set(&f[0], 1, 2, 0);
    d2d_face_set(&f[1], 0, 2, 3);
    geometry->fill.face_count = 2;

    if (!d2d_geometry_outline_add_line_segment(geometry, &v[0], &v[1],
            D2D_OUTLINE_END_JOIN, D2D_OUTLINE_END_JOIN))
        goto fail;
    if (!d2d_geometry_outline_add_line_segment(geometry, &v[1], &v[2],
            D2D_OUTLINE_END_JOIN, D2D_OUTLINE_END_JOIN))
        goto fail;
    if (!d2d_geometry_outline_add_line_segment(geometry, &v[2], &v[3],
            D2D_OUTLINE_END_JOIN, D2D_OUTLINE_END_JOIN))
        goto fail;
    if (!d2d_geometry_outline_add_line_segment(geometry, &v[3], &v[0],
            D2D_OUTLINE_END_JOIN, D2D_OUTLINE_END_JOIN))
        goto fail;

    if (!d2d_geometry_outline_add_join(geometry, &prev[0], &v[0], &next[0]))
        goto fail;
    if (!d2d_geometry_outline_add_join(geometry, &prev[1], &v[1], &next[1]))
        goto fail;
    if (!d2d_geometry_outline_add_join(geometry, &prev[2], &v[2], &next[2]))
        goto fail;
    if (!d2d_geometry_outline_add_join(geometry, &prev[3], &v[3], &next[3]))
        goto fail;

    return S_OK;

fail:
    d2d_geometry_cleanup(geometry);
    return E_OUTOFMEMORY;
}

/* Session 6 (C1): Re-initialize a rectangle geometry for a new rect, reusing
 * the existing fill/outline arrays instead of freeing + reallocating. The
 * arrays are already sized for 4 vertices + 8 outline verts + 8 joins after
 * the first FillRectangle call, so d2d_array_reserve becomes a no-op on every
 * subsequent call. Caller must ensure the geometry was previously initialised
 * as a rectangle geometry (so vtable, factory, transform, and arrays match). */
void d2d_rectangle_geometry_reinit(struct d2d_geometry *geometry, const D2D1_RECT_F *rect)
{
    static const D2D1_POINT_2F prev[] =
    {
        { 1.0f,  0.0f},
        { 0.0f, -1.0f},
        {-1.0f,  0.0f},
        { 0.0f,  1.0f},
    };
    static const D2D1_POINT_2F next[] =
    {
        { 0.0f,  1.0f},
        { 1.0f,  0.0f},
        { 0.0f, -1.0f},
        {-1.0f,  0.0f},
    };
    D2D1_POINT_2F *v;
    struct d2d_face *f;
    float l, r, t, b;

    /* Reset counts — arrays stay allocated. */
    geometry->fill.vertex_count = 0;
    geometry->fill.face_count = 0;
    geometry->fill.bezier_vertex_count = 0;
    geometry->fill.arc_vertex_count = 0;
    geometry->outline.vertex_count = 0;
    geometry->outline.face_count = 0;
    geometry->outline.bezier_count = 0;
    geometry->outline.bezier_face_count = 0;
    geometry->outline.arc_count = 0;
    geometry->outline.arc_face_count = 0;

    geometry->u.rectangle.rect = *rect;

    l = min(rect->left, rect->right);
    r = max(rect->left, rect->right);
    t = min(rect->top, rect->bottom);
    b = max(rect->top, rect->bottom);

    /* fill.vertices already allocated (4 slots) on first init — reuse. */
    v = geometry->fill.vertices;
    d2d_point_set(&v[0], l, t);
    d2d_point_set(&v[1], l, b);
    d2d_point_set(&v[2], r, b);
    d2d_point_set(&v[3], r, t);
    geometry->fill.vertex_count = 4;

    f = geometry->fill.faces;
    d2d_face_set(&f[0], 1, 2, 0);
    d2d_face_set(&f[1], 0, 2, 3);
    geometry->fill.face_count = 2;

    /* Outline tessellation — d2d_array_reserve is a no-op because arrays are
     * already sized from the first init (or a previous reinit with larger
     * rect). These calls just write into the existing buffers. */
    d2d_geometry_outline_add_line_segment(geometry, &v[0], &v[1],
            D2D_OUTLINE_END_JOIN, D2D_OUTLINE_END_JOIN);
    d2d_geometry_outline_add_line_segment(geometry, &v[1], &v[2],
            D2D_OUTLINE_END_JOIN, D2D_OUTLINE_END_JOIN);
    d2d_geometry_outline_add_line_segment(geometry, &v[2], &v[3],
            D2D_OUTLINE_END_JOIN, D2D_OUTLINE_END_JOIN);
    d2d_geometry_outline_add_line_segment(geometry, &v[3], &v[0],
            D2D_OUTLINE_END_JOIN, D2D_OUTLINE_END_JOIN);

    d2d_geometry_outline_add_join(geometry, &prev[0], &v[0], &next[0]);
    d2d_geometry_outline_add_join(geometry, &prev[1], &v[1], &next[1]);
    d2d_geometry_outline_add_join(geometry, &prev[2], &v[2], &next[2]);
    d2d_geometry_outline_add_join(geometry, &prev[3], &v[3], &next[3]);
}

static inline struct d2d_geometry *impl_from_ID2D1RoundedRectangleGeometry(ID2D1RoundedRectangleGeometry *iface)
{
    return CONTAINING_RECORD(iface, struct d2d_geometry, ID2D1Geometry_iface);
}

static HRESULT STDMETHODCALLTYPE d2d_rounded_rectangle_geometry_QueryInterface(ID2D1RoundedRectangleGeometry *iface,
        REFIID iid, void **out)
{
    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (IsEqualGUID(iid, &IID_ID2D1RoundedRectangleGeometry)
            || IsEqualGUID(iid, &IID_ID2D1Geometry)
            || IsEqualGUID(iid, &IID_ID2D1Resource)
            || IsEqualGUID(iid, &IID_IUnknown))
    {
        ID2D1RoundedRectangleGeometry_AddRef(iface);
        *out = iface;
        return S_OK;
    }

    WARN("%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid(iid));

    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE d2d_rounded_rectangle_geometry_AddRef(ID2D1RoundedRectangleGeometry *iface)
{
    struct d2d_geometry *geometry = impl_from_ID2D1RoundedRectangleGeometry(iface);
    ULONG refcount = InterlockedIncrement(&geometry->refcount);

    TRACE("%p increasing refcount to %lu.\n", iface, refcount);

    return refcount;
}

static ULONG STDMETHODCALLTYPE d2d_rounded_rectangle_geometry_Release(ID2D1RoundedRectangleGeometry *iface)
{
    struct d2d_geometry *geometry = impl_from_ID2D1RoundedRectangleGeometry(iface);
    ULONG refcount = InterlockedDecrement(&geometry->refcount);

    TRACE("%p decreasing refcount to %lu.\n", iface, refcount);

    if (!refcount)
    {
        d2d_geometry_cleanup(geometry);
        free(geometry);
    }

    return refcount;
}

static void STDMETHODCALLTYPE d2d_rounded_rectangle_geometry_GetFactory(ID2D1RoundedRectangleGeometry *iface,
        ID2D1Factory **factory)
{
    struct d2d_geometry *geometry = impl_from_ID2D1RoundedRectangleGeometry(iface);

    TRACE("iface %p, factory %p.\n", iface, factory);

    ID2D1Factory_AddRef(*factory = geometry->factory);
}

static HRESULT STDMETHODCALLTYPE d2d_rounded_rectangle_geometry_GetBounds(ID2D1RoundedRectangleGeometry *iface,
        const D2D1_MATRIX_3X2_F *transform, D2D1_RECT_F *bounds)
{
    FIXME("iface %p, transform %p, bounds %p stub!\n", iface, transform, bounds);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d2d_rounded_rectangle_geometry_GetWidenedBounds(ID2D1RoundedRectangleGeometry *iface,
        float stroke_width, ID2D1StrokeStyle *stroke_style, const D2D1_MATRIX_3X2_F *transform,
        float tolerance, D2D1_RECT_F *bounds)
{
    D2D1_RECT_F fill_bounds;
    HRESULT hr;

    TRACE("iface %p, stroke_width %.8e, stroke_style %p, transform %p, tolerance %.8e, bounds %p.\n",
            iface, stroke_width, stroke_style, transform, tolerance, bounds);

    if (tolerance <= 0.0f)
        tolerance = D2D1_DEFAULT_FLATTENING_TOLERANCE;

    if (FAILED(hr = ID2D1RoundedRectangleGeometry_GetBounds(iface, transform, &fill_bounds)))
        return hr;

    d2d_geometry_widen_bounds(&fill_bounds, stroke_width, stroke_style, bounds);

    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d2d_rounded_rectangle_geometry_StrokeContainsPoint(
        ID2D1RoundedRectangleGeometry *iface, D2D1_POINT_2F point, float stroke_width,
        ID2D1StrokeStyle *stroke_style, const D2D1_MATRIX_3X2_F *transform, float tolerance, BOOL *contains)
{
    FIXME("iface %p, point %s, stroke_width %.8e, stroke_style %p, transform %p, tolerance %.8e, contains %p stub!\n",
            iface, debug_d2d_point_2f(&point), stroke_width, stroke_style, transform, tolerance, contains);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d2d_rounded_rectangle_geometry_FillContainsPoint(ID2D1RoundedRectangleGeometry *iface,
        D2D1_POINT_2F point, const D2D1_MATRIX_3X2_F *transform, float tolerance, BOOL *contains)
{
    struct d2d_geometry *geometry = impl_from_ID2D1RoundedRectangleGeometry(iface);

    TRACE("iface %p, point %s, transform %p, tolerance %.8e, contains %p.\n",
            iface, debug_d2d_point_2f(&point), transform, tolerance, contains);

    return d2d_geometry_fill_contains_point(&geometry->ID2D1Geometry_iface, point, transform, tolerance, contains);
}

static HRESULT STDMETHODCALLTYPE d2d_rounded_rectangle_geometry_CompareWithGeometry(
        ID2D1RoundedRectangleGeometry *iface, ID2D1Geometry *geometry,
        const D2D1_MATRIX_3X2_F *transform, float tolerance, D2D1_GEOMETRY_RELATION *relation)
{
    FIXME("iface %p, geometry %p, transform %p, tolerance %.8e, relation %p stub!\n",
            iface, geometry, transform, tolerance, relation);

    return E_NOTIMPL;
}

static inline void d2d_point_translate(D2D1_POINT_2F *point, float x, float y)
{
    point->x += x;
    point->y += y;
}

static inline void d2d_bezier_segment_translate(D2D1_BEZIER_SEGMENT *segment, float x, float y)
{
    d2d_point_translate(&segment->point1, x, y);
    d2d_point_translate(&segment->point2, x, y);
    d2d_point_translate(&segment->point3, x, y);
}

static HRESULT STDMETHODCALLTYPE d2d_rounded_rectangle_geometry_Simplify(ID2D1RoundedRectangleGeometry *iface,
        D2D1_GEOMETRY_SIMPLIFICATION_OPTION option, const D2D1_MATRIX_3X2_F *transform, float tolerance,
        ID2D1SimplifiedGeometrySink *sink)
{
    struct d2d_geometry *geometry = impl_from_ID2D1RoundedRectangleGeometry(iface);
    const D2D1_ROUNDED_RECT *r = &geometry->u.rounded_rectangle.rounded_rect;
    struct d2d_figure figure = { 0 };
    D2D1_BEZIER_SEGMENT segments[4];
    D2D1_POINT_2F start_point, p;
    D2D1_ELLIPSE ellipse;
    bool ret;

    TRACE("iface %p, option %#x, transform %p, tolerance %.8e, sink %p.\n",
            iface, option, transform, tolerance, sink);

    d2d_point_set(&ellipse.point, 0.0f, 0.0f);
    ellipse.radiusX = r->radiusX;
    ellipse.radiusY = r->radiusY;

    d2d_ellipse_to_segments(&ellipse, &start_point, segments);

    d2d_point_set(&p, r->rect.left + r->radiusX, r->rect.top + r->radiusY);
    d2d_point_translate(&start_point, p.x, p.y);
    d2d_bezier_segment_translate(&segments[0], p.x, p.y);
    d2d_point_set(&p, r->rect.right - r->radiusX, r->rect.top + r->radiusY);
    d2d_bezier_segment_translate(&segments[1], p.x, p.y);
    d2d_point_set(&p, r->rect.right - r->radiusX, r->rect.bottom - r->radiusY);
    d2d_bezier_segment_translate(&segments[2], p.x, p.y);
    d2d_point_set(&p, r->rect.left + r->radiusX, r->rect.bottom - r->radiusY);
    d2d_bezier_segment_translate(&segments[3], p.x, p.y);

    ret = d2d_figure_begin(&figure, start_point, D2D1_FIGURE_BEGIN_FILLED);
    ret = ret && d2d_figure_add_beziers(&figure, &segments[0], 1);
    d2d_point_set(&p, r->rect.right - r->radiusX, r->rect.top);
    ret = ret && d2d_figure_add_lines(&figure, &p, 1);
    ret = ret && d2d_figure_add_beziers(&figure, &segments[1], 1);
    d2d_point_set(&p, r->rect.right, r->rect.bottom - r->radiusY);
    ret = ret && d2d_figure_add_lines(&figure, &p, 1);
    ret = ret && d2d_figure_add_beziers(&figure, &segments[2], 1);
    d2d_point_set(&p, r->rect.left + r->radiusX, r->rect.bottom);
    ret = ret && d2d_figure_add_lines(&figure, &p, 1);
    ret = ret && d2d_figure_add_beziers(&figure, &segments[3], 1);
    if (!ret)
    {
        d2d_figure_cleanup(&figure);
        return E_OUTOFMEMORY;
    }

    d2d_figure_end(&figure, D2D1_FIGURE_END_CLOSED);

    d2d_figure_simplify(&figure, option, transform, tolerance, sink);
    d2d_figure_cleanup(&figure);

    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d2d_rounded_rectangle_geometry_Tessellate(ID2D1RoundedRectangleGeometry *iface,
        const D2D1_MATRIX_3X2_F *transform, float tolerance, ID2D1TessellationSink *sink)
{
    struct d2d_geometry *geometry = impl_from_ID2D1RoundedRectangleGeometry(iface);

    TRACE("iface %p, transform %p, tolerance %.8e, sink %p.\n", iface, transform, tolerance, sink);

    return d2d_geometry_tessellate(&geometry->ID2D1Geometry_iface, transform, tolerance, sink);
}

static HRESULT STDMETHODCALLTYPE d2d_rounded_rectangle_geometry_CombineWithGeometry(
        ID2D1RoundedRectangleGeometry *iface, ID2D1Geometry *geometry, D2D1_COMBINE_MODE combine_mode,
        const D2D1_MATRIX_3X2_F *transform, float tolerance, ID2D1SimplifiedGeometrySink *sink)
{
    struct d2d_geometry *g = impl_from_ID2D1RoundedRectangleGeometry(iface);

    TRACE("iface %p, geometry %p, combine_mode %#x, transform %p, tolerance %.8e, sink %p.\n",
            iface, geometry, combine_mode, transform, tolerance, sink);

    return d2d_geometry_combine(&g->ID2D1Geometry_iface, geometry, combine_mode, transform,
            tolerance, sink);
}

static HRESULT STDMETHODCALLTYPE d2d_rounded_rectangle_geometry_Outline(ID2D1RoundedRectangleGeometry *iface,
        const D2D1_MATRIX_3X2_F *transform, float tolerance, ID2D1SimplifiedGeometrySink *sink)
{
    struct d2d_geometry *geometry = impl_from_ID2D1RoundedRectangleGeometry(iface);

    TRACE("iface %p, transform %p, tolerance %.8e, sink %p.\n", iface, transform, tolerance, sink);

    return d2d_geometry_outline(&geometry->ID2D1Geometry_iface, transform, tolerance, sink);
}

static HRESULT STDMETHODCALLTYPE d2d_rounded_rectangle_geometry_ComputeArea(ID2D1RoundedRectangleGeometry *iface,
        const D2D1_MATRIX_3X2_F *transform, float tolerance, float *area)
{
    struct d2d_geometry *geometry = impl_from_ID2D1RoundedRectangleGeometry(iface);

    TRACE("iface %p, transform %p, tolerance %.8e, area %p.\n", iface, transform, tolerance, area);

    return d2d_geometry_compute_area(&geometry->ID2D1Geometry_iface, transform, tolerance, area);
}

static HRESULT STDMETHODCALLTYPE d2d_rounded_rectangle_geometry_ComputeLength(ID2D1RoundedRectangleGeometry *iface,
        const D2D1_MATRIX_3X2_F *transform, float tolerance, float *length)
{
    FIXME("iface %p, transform %p, tolerance %.8e, length %p stub!\n", iface, transform, tolerance, length);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d2d_rounded_rectangle_geometry_ComputePointAtLength(
        ID2D1RoundedRectangleGeometry *iface, float length, const D2D1_MATRIX_3X2_F *transform,
        float tolerance, D2D1_POINT_2F *point, D2D1_POINT_2F *tangent)
{
    FIXME("iface %p, length %.8e, transform %p, tolerance %.8e, point %p, tangent %p stub!\n",
            iface, length, transform, tolerance, point, tangent);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d2d_rounded_rectangle_geometry_Widen(ID2D1RoundedRectangleGeometry *iface,
        float stroke_width, ID2D1StrokeStyle *stroke_style, const D2D1_MATRIX_3X2_F *transform,
        float tolerance, ID2D1SimplifiedGeometrySink *sink)
{
    FIXME("iface %p, stroke_width %.8e, stroke_style %p, transform %p, tolerance %.8e, sink %p stub!\n",
            iface, stroke_width, stroke_style, transform, tolerance, sink);

    return E_NOTIMPL;
}

static void STDMETHODCALLTYPE d2d_rounded_rectangle_geometry_GetRoundedRect(ID2D1RoundedRectangleGeometry *iface,
        D2D1_ROUNDED_RECT *rounded_rect)
{
    struct d2d_geometry *geometry = impl_from_ID2D1RoundedRectangleGeometry(iface);

    TRACE("iface %p, rounded_rect %p.\n", iface, rounded_rect);

    *rounded_rect = geometry->u.rounded_rectangle.rounded_rect;
}

static const struct ID2D1RoundedRectangleGeometryVtbl d2d_rounded_rectangle_geometry_vtbl =
{
    d2d_rounded_rectangle_geometry_QueryInterface,
    d2d_rounded_rectangle_geometry_AddRef,
    d2d_rounded_rectangle_geometry_Release,
    d2d_rounded_rectangle_geometry_GetFactory,
    d2d_rounded_rectangle_geometry_GetBounds,
    d2d_rounded_rectangle_geometry_GetWidenedBounds,
    d2d_rounded_rectangle_geometry_StrokeContainsPoint,
    d2d_rounded_rectangle_geometry_FillContainsPoint,
    d2d_rounded_rectangle_geometry_CompareWithGeometry,
    d2d_rounded_rectangle_geometry_Simplify,
    d2d_rounded_rectangle_geometry_Tessellate,
    d2d_rounded_rectangle_geometry_CombineWithGeometry,
    d2d_rounded_rectangle_geometry_Outline,
    d2d_rounded_rectangle_geometry_ComputeArea,
    d2d_rounded_rectangle_geometry_ComputeLength,
    d2d_rounded_rectangle_geometry_ComputePointAtLength,
    d2d_rounded_rectangle_geometry_Widen,
    d2d_rounded_rectangle_geometry_GetRoundedRect,
};

static void d2d_rounded_rectangle_geometry_stream(struct d2d_geometry *geometry,
        const D2D_MATRIX_3X2_F *transform, ID2D1GeometrySink *sink)
{
    const D2D1_ROUNDED_RECT *r = &geometry->u.rounded_rectangle.rounded_rect;
    D2D1_ARC_SEGMENT arcs[4];
    D2D1_POINT_2F points[4];

    if (r->radiusX == 0.0f || r->radiusY == 0.0f)
        return d2d_rectangle_stream(&r->rect, transform, sink);

    arcs[0].size.width = r->radiusX;
    arcs[0].size.height = r->radiusY;
    arcs[0].rotationAngle = 0.0f;
    arcs[0].sweepDirection = D2D1_SWEEP_DIRECTION_CLOCKWISE;
    arcs[0].arcSize = D2D1_ARC_SIZE_SMALL;
    arcs[1] = arcs[2] = arcs[3] = arcs[0];

    d2d_point_set(&points[0], r->rect.left, r->rect.top + r->radiusY);
    d2d_point_set(&points[1], r->rect.right - r->radiusX, r->rect.top);
    d2d_point_set(&points[2], r->rect.right, r->rect.bottom - r->radiusY);
    d2d_point_set(&points[3], r->rect.left + r->radiusX, r->rect.bottom);

    d2d_point_set(&arcs[0].point, r->rect.left + r->radiusX, r->rect.top);
    d2d_point_set(&arcs[1].point, r->rect.right, r->rect.top + r->radiusY);
    d2d_point_set(&arcs[2].point, r->rect.right - r->radiusX, r->rect.bottom);
    d2d_point_set(&arcs[3].point, r->rect.left, r->rect.bottom - r->radiusY);

    if (transform)
    {
        for (int i = 0; i < ARRAYSIZE(points); ++i)
            d2d_point_transform(&points[i], transform, points[i].x, points[i].y);
        for (int i = 0; i < ARRAYSIZE(arcs); ++i)
            d2d_arc_transform(&arcs[i], transform);
    }

    ID2D1GeometrySink_BeginFigure(sink, points[0], D2D1_FIGURE_BEGIN_FILLED);

    ID2D1GeometrySink_AddArc(sink, &arcs[0]);
    ID2D1GeometrySink_AddLine(sink, points[1]);
    ID2D1GeometrySink_AddArc(sink, &arcs[1]);
    ID2D1GeometrySink_AddLine(sink, points[2]);
    ID2D1GeometrySink_AddArc(sink, &arcs[2]);
    ID2D1GeometrySink_AddLine(sink, points[3]);
    ID2D1GeometrySink_AddArc(sink, &arcs[3]);

    ID2D1GeometrySink_EndFigure(sink, D2D1_FIGURE_END_CLOSED);
}

static const struct d2d_geometry_ops d2d_rounded_rectangle_geometry_ops =
{
    .stream = d2d_rounded_rectangle_geometry_stream,
};

/* The fill of a rounded rectangle: eight vertices on the straight edges, six
 * faces between them and an arc triangle per corner. The fill arrays are
 * reused when they are already there, which is what the reinit below relies
 * on. v1..v4 receive the corners, the outline tessellation needs them too.
 *
 * Where two corners take up a whole side, as those of a pill do, the two
 * vertices on that side are one point, and the faces take the first of the two
 * for both; a face left without an area is dropped. The fill antialiasing
 * finds the mesh edge a corner's arc runs along by the positions of its two
 * ends, and for a position it finds the first vertex there. With the second
 * one in the mesh the chord of the arc that starts on it was an edge between
 * two other vertices and was taken for a piece of the outline: the fill ramped
 * down towards it inside the figure, 133 of 255 for a pixel centre 0.016
 * pixels from the chord of a pill with radii 3 and 3.66, and the face without
 * an area on the opposite side put a skirt on top of the arc there. Two such
 * vertices a float or two apart, which is what left + radius and right -
 * radius come to for some coordinates, are put on the same point. */
static BOOL d2d_rounded_rectangle_geometry_fill(struct d2d_geometry *geometry,
        const D2D1_ROUNDED_RECT *rounded_rect, D2D1_POINT_2F *corners)
{
    static const UINT8 faces[6][3] = {{0, 7, 6}, {0, 6, 5}, {0, 5, 4}, {0, 4, 1}, {1, 4, 3}, {1, 3, 2}};
    D2D1_POINT_2F *v, *v1 = &corners[0], *v2 = &corners[1], *v3 = &corners[2], *v4 = &corners[3];
    UINT8 map[8] = {0, 1, 2, 3, 4, 5, 6, 7};
    float l, r, t, b, x0, x1, y0, y1;
    struct d2d_face *f;
    unsigned int i, n;
    float rx, ry;

    if (!geometry->fill.vertices && !(geometry->fill.vertices = malloc(8 * sizeof(*geometry->fill.vertices))))
        return FALSE;
    if (!d2d_array_reserve((void **)&geometry->fill.faces,
            &geometry->fill.faces_size, 6, sizeof(*geometry->fill.faces)))
        return FALSE;

    l = min(rounded_rect->rect.left, rounded_rect->rect.right);
    r = max(rounded_rect->rect.left, rounded_rect->rect.right);
    t = min(rounded_rect->rect.top, rounded_rect->rect.bottom);
    b = max(rounded_rect->rect.top, rounded_rect->rect.bottom);

    rx = min(rounded_rect->radiusX, 0.5f * (r - l));
    ry = min(rounded_rect->radiusY, 0.5f * (b - t));

    d2d_point_set(v1, r, t);
    d2d_point_set(v2, r, b);
    d2d_point_set(v3, l, b);
    d2d_point_set(v4, l, t);

    x0 = l + rx;
    x1 = r - rx;
    y0 = t + ry;
    y1 = b - ry;
    if (x1 - x0 <= 2.0f * FLT_EPSILON * max(fabsf(l), fabsf(r)))
    {
        x1 = x0;
        map[1] = 0;
        map[5] = 4;
    }
    if (y1 - y0 <= 2.0f * FLT_EPSILON * max(fabsf(t), fabsf(b)))
    {
        y1 = y0;
        map[3] = 2;
        map[7] = 6;
    }

    v = geometry->fill.vertices;
    d2d_point_set(&v[0], x0, t);
    d2d_point_set(&v[1], x1, t);
    d2d_point_set(&v[2], r, y0);
    d2d_point_set(&v[3], r, y1);
    d2d_point_set(&v[4], x1, b);
    d2d_point_set(&v[5], x0, b);
    d2d_point_set(&v[6], l, y1);
    d2d_point_set(&v[7], l, y0);
    geometry->fill.vertex_count = 8;

    f = geometry->fill.faces;
    for (i = 0, n = 0; i < ARRAY_SIZE(faces); ++i)
    {
        UINT8 i0 = map[faces[i][0]], i1 = map[faces[i][1]], i2 = map[faces[i][2]];

        if (i0 == i1 || i1 == i2 || i0 == i2)
            continue;
        d2d_face_set(&f[n++], i0, i1, i2);
    }
    geometry->fill.face_count = n;

    if (!d2d_geometry_fill_add_arc_triangle(geometry, &v[1], v1, &v[2]))
        return FALSE;
    if (!d2d_geometry_fill_add_arc_triangle(geometry, &v[3], v2, &v[4]))
        return FALSE;
    if (!d2d_geometry_fill_add_arc_triangle(geometry, &v[5], v3, &v[6]))
        return FALSE;
    if (!d2d_geometry_fill_add_arc_triangle(geometry, &v[7], v4, &v[0]))
        return FALSE;

    return TRUE;
}

/* Re-initialises a rounded rectangle geometry for another rounded rectangle,
 * fill only: the outline is left empty, so the geometry can only be filled.
 * FillRoundedRectangle() keeps one such geometry per device context instead
 * of building a factory object, with its outline tessellation, for every call
 * (Cymatics Hotline draws its LCD dot matrix as 1931 rounded rectangles per
 * frame). The geometry has to have been initialised as a rounded rectangle. */
void d2d_rounded_rectangle_geometry_reinit_fill(struct d2d_geometry *geometry,
        const D2D1_ROUNDED_RECT *rounded_rect)
{
    D2D1_POINT_2F corners[4];

    geometry->fill.vertex_count = 0;
    geometry->fill.face_count = 0;
    geometry->fill.bezier_vertex_count = 0;
    geometry->fill.arc_vertex_count = 0;
    geometry->outline.vertex_count = 0;
    geometry->outline.face_count = 0;
    geometry->outline.bezier_count = 0;
    geometry->outline.bezier_face_count = 0;
    geometry->outline.arc_count = 0;
    geometry->outline.arc_face_count = 0;

    geometry->u.rounded_rectangle.rounded_rect = *rounded_rect;
    /* The arrays are sized from the first initialisation, so this cannot fail. */
    d2d_rounded_rectangle_geometry_fill(geometry, rounded_rect, corners);
}

HRESULT d2d_rounded_rectangle_geometry_init(struct d2d_geometry *geometry,
        ID2D1Factory *factory, const D2D1_ROUNDED_RECT *rounded_rect)
{
    D2D1_POINT_2F *v, corners[4], *v1 = &corners[0], *v2 = &corners[1], *v3 = &corners[2], *v4 = &corners[3];

    d2d_geometry_init(geometry, factory, &identity, (ID2D1GeometryVtbl *)&d2d_rounded_rectangle_geometry_vtbl,
            &d2d_rounded_rectangle_geometry_ops);
    geometry->u.rounded_rectangle.rounded_rect = *rounded_rect;

    if (!d2d_rounded_rectangle_geometry_fill(geometry, rounded_rect, corners))
        goto fail;
    v = geometry->fill.vertices;

    if (!d2d_geometry_outline_add_line_segment(geometry, &v[0], &v[1],
            D2D_OUTLINE_END_JOIN, D2D_OUTLINE_END_JOIN))
        goto fail;
    if (!d2d_geometry_outline_add_arc_quadrant(geometry, &v[1], v1, &v[2]))
        goto fail;
    if (!d2d_geometry_outline_add_line_segment(geometry, &v[2], &v[3],
            D2D_OUTLINE_END_JOIN, D2D_OUTLINE_END_JOIN))
        goto fail;
    if (!d2d_geometry_outline_add_arc_quadrant(geometry, &v[3], v2, &v[4]))
        goto fail;
    if (!d2d_geometry_outline_add_line_segment(geometry, &v[4], &v[5],
            D2D_OUTLINE_END_JOIN, D2D_OUTLINE_END_JOIN))
        goto fail;
    if (!d2d_geometry_outline_add_arc_quadrant(geometry, &v[5], v3, &v[6]))
        goto fail;
    if (!d2d_geometry_outline_add_line_segment(geometry, &v[6], &v[7],
            D2D_OUTLINE_END_JOIN, D2D_OUTLINE_END_JOIN))
        goto fail;
    if (!d2d_geometry_outline_add_arc_quadrant(geometry, &v[7], v4, &v[0]))
        goto fail;

    return S_OK;

fail:
    d2d_geometry_cleanup(geometry);
    return E_OUTOFMEMORY;
}

static inline struct d2d_geometry *impl_from_ID2D1TransformedGeometry(ID2D1TransformedGeometry *iface)
{
    return CONTAINING_RECORD(iface, struct d2d_geometry, ID2D1Geometry_iface);
}

static HRESULT STDMETHODCALLTYPE d2d_transformed_geometry_QueryInterface(ID2D1TransformedGeometry *iface,
        REFIID iid, void **out)
{
    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (IsEqualGUID(iid, &IID_ID2D1TransformedGeometry)
            || IsEqualGUID(iid, &IID_ID2D1Geometry)
            || IsEqualGUID(iid, &IID_ID2D1Resource)
            || IsEqualGUID(iid, &IID_IUnknown))
    {
        ID2D1TransformedGeometry_AddRef(iface);
        *out = iface;
        return S_OK;
    }

    WARN("%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid(iid));

    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE d2d_transformed_geometry_AddRef(ID2D1TransformedGeometry *iface)
{
    struct d2d_geometry *geometry = impl_from_ID2D1TransformedGeometry(iface);
    ULONG refcount = InterlockedIncrement(&geometry->refcount);

    TRACE("%p increasing refcount to %lu.\n", iface, refcount);

    return refcount;
}

static ULONG STDMETHODCALLTYPE d2d_transformed_geometry_Release(ID2D1TransformedGeometry *iface)
{
    struct d2d_geometry *geometry = impl_from_ID2D1TransformedGeometry(iface);
    ULONG refcount = InterlockedDecrement(&geometry->refcount);

    TRACE("%p decreasing refcount to %lu.\n", iface, refcount);

    if (!refcount)
    {
        geometry->outline.arc_faces = NULL;
        geometry->outline.arcs = NULL;
        geometry->outline.bezier_faces = NULL;
        geometry->outline.beziers = NULL;
        geometry->outline.faces = NULL;
        geometry->outline.vertices = NULL;
        geometry->fill.arc_vertices = NULL;
        geometry->fill.bezier_vertices = NULL;
        geometry->fill.faces = NULL;
        geometry->fill.vertices = NULL;
        ID2D1Geometry_Release(geometry->u.transformed.src_geometry);
        d2d_geometry_cleanup(geometry);
        free(geometry);
    }

    return refcount;
}

static void STDMETHODCALLTYPE d2d_transformed_geometry_GetFactory(ID2D1TransformedGeometry *iface,
        ID2D1Factory **factory)
{
    struct d2d_geometry *geometry = impl_from_ID2D1TransformedGeometry(iface);

    TRACE("iface %p, factory %p.\n", iface, factory);

    ID2D1Factory_AddRef(*factory = geometry->factory);
}

static HRESULT STDMETHODCALLTYPE d2d_transformed_geometry_GetBounds(ID2D1TransformedGeometry *iface,
        const D2D1_MATRIX_3X2_F *transform, D2D1_RECT_F *bounds)
{
    struct d2d_geometry *geometry = impl_from_ID2D1TransformedGeometry(iface);
    D2D1_MATRIX_3X2_F g;

    TRACE("iface %p, transform %p, bounds %p.\n", iface, transform, bounds);

    g = geometry->u.transformed.transform;
    if (transform)
        d2d_matrix_multiply(&g, transform);

    return ID2D1Geometry_GetBounds(geometry->u.transformed.src_geometry, &g, bounds);
}

static HRESULT STDMETHODCALLTYPE d2d_transformed_geometry_GetWidenedBounds(ID2D1TransformedGeometry *iface,
        float stroke_width, ID2D1StrokeStyle *stroke_style, const D2D1_MATRIX_3X2_F *transform,
        float tolerance, D2D1_RECT_F *bounds)
{
    D2D1_RECT_F fill_bounds;
    HRESULT hr;

    TRACE("iface %p, stroke_width %.8e, stroke_style %p, transform %p, tolerance %.8e, bounds %p.\n",
            iface, stroke_width, stroke_style, transform, tolerance, bounds);

    if (tolerance <= 0.0f)
        tolerance = D2D1_DEFAULT_FLATTENING_TOLERANCE;

    if (FAILED(hr = ID2D1TransformedGeometry_GetBounds(iface, transform, &fill_bounds)))
        return hr;

    d2d_geometry_widen_bounds(&fill_bounds, stroke_width, stroke_style, bounds);

    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d2d_transformed_geometry_StrokeContainsPoint(ID2D1TransformedGeometry *iface,
        D2D1_POINT_2F point, float stroke_width, ID2D1StrokeStyle *stroke_style, const D2D1_MATRIX_3X2_F *transform,
        float tolerance, BOOL *contains)
{
    struct d2d_geometry *geometry = impl_from_ID2D1TransformedGeometry(iface);
    D2D1_MATRIX_3X2_F g;

    TRACE("iface %p, point %s, stroke_width %.8e, stroke_style %p, transform %p, tolerance %.8e, contains %p.\n",
            iface, debug_d2d_point_2f(&point), stroke_width, stroke_style, transform, tolerance, contains);

    g = geometry->u.transformed.transform;
    stroke_width /= g.m11;
    if (transform)
        d2d_matrix_multiply(&g, transform);

    if (tolerance <= 0.0f)
        tolerance = D2D1_DEFAULT_FLATTENING_TOLERANCE;

    return ID2D1Geometry_StrokeContainsPoint(geometry->u.transformed.src_geometry, point, stroke_width, stroke_style,
            &g, tolerance, contains);
}

static HRESULT STDMETHODCALLTYPE d2d_transformed_geometry_FillContainsPoint(ID2D1TransformedGeometry *iface,
        D2D1_POINT_2F point, const D2D1_MATRIX_3X2_F *transform, float tolerance, BOOL *contains)
{
    struct d2d_geometry *geometry = impl_from_ID2D1TransformedGeometry(iface);
    D2D1_MATRIX_3X2_F g;

    TRACE("iface %p, point %s, transform %p, tolerance %.8e, contains %p.\n",
            iface, debug_d2d_point_2f(&point), transform, tolerance, contains);

    g = geometry->u.transformed.transform;
    if (transform)
        d2d_matrix_multiply(&g, transform);

    return ID2D1Geometry_FillContainsPoint(geometry->u.transformed.src_geometry, point, &g, tolerance, contains);
}

static HRESULT STDMETHODCALLTYPE d2d_transformed_geometry_CompareWithGeometry(ID2D1TransformedGeometry *iface,
        ID2D1Geometry *geometry, const D2D1_MATRIX_3X2_F *transform, float tolerance, D2D1_GEOMETRY_RELATION *relation)
{
    FIXME("iface %p, geometry %p, transform %p, tolerance %.8e, relation %p stub!\n",
            iface, geometry, transform, tolerance, relation);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d2d_transformed_geometry_Simplify(ID2D1TransformedGeometry *iface,
        D2D1_GEOMETRY_SIMPLIFICATION_OPTION option, const D2D1_MATRIX_3X2_F *transform, float tolerance,
        ID2D1SimplifiedGeometrySink *sink)
{
    struct d2d_geometry *geometry = impl_from_ID2D1TransformedGeometry(iface);
    D2D1_MATRIX_3X2_F g;

    TRACE("iface %p, option %#x, transform %p, tolerance %.8e, sink %p.\n",
            iface, option, transform, tolerance, sink);

    g = geometry->u.transformed.transform;
    if (transform)
        d2d_matrix_multiply(&g, transform);

    return ID2D1Geometry_Simplify(geometry->u.transformed.src_geometry, option, &g, tolerance, sink);
}

static HRESULT STDMETHODCALLTYPE d2d_transformed_geometry_Tessellate(ID2D1TransformedGeometry *iface,
        const D2D1_MATRIX_3X2_F *transform, float tolerance, ID2D1TessellationSink *sink)
{
    struct d2d_geometry *geometry = impl_from_ID2D1TransformedGeometry(iface);
    D2D1_MATRIX_3X2_F g;

    TRACE("iface %p, transform %p, tolerance %.8e, sink %p.\n", iface, transform, tolerance, sink);

    g = geometry->u.transformed.transform;
    if (transform)
        d2d_matrix_multiply(&g, transform);

    return ID2D1Geometry_Tessellate(geometry->u.transformed.src_geometry, &g, tolerance, sink);
}

static HRESULT STDMETHODCALLTYPE d2d_transformed_geometry_CombineWithGeometry(ID2D1TransformedGeometry *iface,
        ID2D1Geometry *geometry, D2D1_COMBINE_MODE combine_mode, const D2D1_MATRIX_3X2_F *transform,
        float tolerance, ID2D1SimplifiedGeometrySink *sink)
{
    struct d2d_geometry *g = impl_from_ID2D1TransformedGeometry(iface);

    TRACE("iface %p, geometry %p, combine_mode %#x, transform %p, tolerance %.8e, sink %p.\n",
            iface, geometry, combine_mode, transform, tolerance, sink);

    return d2d_geometry_combine(&g->ID2D1Geometry_iface, geometry, combine_mode, transform,
            tolerance, sink);
}

static HRESULT STDMETHODCALLTYPE d2d_transformed_geometry_Outline(ID2D1TransformedGeometry *iface,
        const D2D1_MATRIX_3X2_F *transform, float tolerance, ID2D1SimplifiedGeometrySink *sink)
{
    struct d2d_geometry *geometry = impl_from_ID2D1TransformedGeometry(iface);

    TRACE("iface %p, transform %p, tolerance %.8e, sink %p.\n", iface, transform, tolerance, sink);

    return d2d_geometry_outline(&geometry->ID2D1Geometry_iface, transform, tolerance, sink);
}

static HRESULT STDMETHODCALLTYPE d2d_transformed_geometry_ComputeArea(ID2D1TransformedGeometry *iface,
        const D2D1_MATRIX_3X2_F *transform, float tolerance, float *area)
{
    struct d2d_geometry *geometry = impl_from_ID2D1TransformedGeometry(iface);
    D2D1_MATRIX_3X2_F g;

    TRACE("iface %p, transform %p, tolerance %.8e, area %p.\n", iface, transform, tolerance, area);

    g = geometry->u.transformed.transform;
    if (transform)
        d2d_matrix_multiply(&g, transform);

    return ID2D1Geometry_ComputeArea(geometry->u.transformed.src_geometry, &g, tolerance, area);
}

static HRESULT STDMETHODCALLTYPE d2d_transformed_geometry_ComputeLength(ID2D1TransformedGeometry *iface,
        const D2D1_MATRIX_3X2_F *transform, float tolerance, float *length)
{
    FIXME("iface %p, transform %p, tolerance %.8e, length %p stub!\n", iface, transform, tolerance, length);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d2d_transformed_geometry_ComputePointAtLength(ID2D1TransformedGeometry *iface,
        float length, const D2D1_MATRIX_3X2_F *transform, float tolerance, D2D1_POINT_2F *point,
        D2D1_POINT_2F *tangent)
{
    FIXME("iface %p, length %.8e, transform %p, tolerance %.8e, point %p, tangent %p stub!\n",
            iface, length, transform, tolerance, point, tangent);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d2d_transformed_geometry_Widen(ID2D1TransformedGeometry *iface, float stroke_width,
        ID2D1StrokeStyle *stroke_style, const D2D1_MATRIX_3X2_F *transform, float tolerance,
        ID2D1SimplifiedGeometrySink *sink)
{
    FIXME("iface %p, stroke_width %.8e, stroke_style %p, transform %p, tolerance %.8e, sink %p stub!\n",
            iface, stroke_width, stroke_style, transform, tolerance, sink);

    return E_NOTIMPL;
}

static void STDMETHODCALLTYPE d2d_transformed_geometry_GetSourceGeometry(ID2D1TransformedGeometry *iface,
        ID2D1Geometry **src_geometry)
{
    struct d2d_geometry *geometry = impl_from_ID2D1TransformedGeometry(iface);

    TRACE("iface %p, src_geometry %p.\n", iface, src_geometry);

    ID2D1Geometry_AddRef(*src_geometry = geometry->u.transformed.src_geometry);
}

static void STDMETHODCALLTYPE d2d_transformed_geometry_GetTransform(ID2D1TransformedGeometry *iface,
        D2D1_MATRIX_3X2_F *transform)
{
    struct d2d_geometry *geometry = impl_from_ID2D1TransformedGeometry(iface);

    TRACE("iface %p, transform %p.\n", iface, transform);

    *transform = geometry->u.transformed.transform;
}

static const struct ID2D1TransformedGeometryVtbl d2d_transformed_geometry_vtbl =
{
    d2d_transformed_geometry_QueryInterface,
    d2d_transformed_geometry_AddRef,
    d2d_transformed_geometry_Release,
    d2d_transformed_geometry_GetFactory,
    d2d_transformed_geometry_GetBounds,
    d2d_transformed_geometry_GetWidenedBounds,
    d2d_transformed_geometry_StrokeContainsPoint,
    d2d_transformed_geometry_FillContainsPoint,
    d2d_transformed_geometry_CompareWithGeometry,
    d2d_transformed_geometry_Simplify,
    d2d_transformed_geometry_Tessellate,
    d2d_transformed_geometry_CombineWithGeometry,
    d2d_transformed_geometry_Outline,
    d2d_transformed_geometry_ComputeArea,
    d2d_transformed_geometry_ComputeLength,
    d2d_transformed_geometry_ComputePointAtLength,
    d2d_transformed_geometry_Widen,
    d2d_transformed_geometry_GetSourceGeometry,
    d2d_transformed_geometry_GetTransform,
};

static void d2d_geometry_stream(ID2D1Geometry *iface, const D2D_MATRIX_3X2_F *transform,
        ID2D1GeometrySink *sink)
{
    struct d2d_geometry *geometry = unsafe_impl_from_ID2D1Geometry(iface);
    geometry->ops->stream(geometry, transform, sink);
}

static void d2d_transformed_geometry_stream(struct d2d_geometry *geometry,
        const D2D_MATRIX_3X2_F *transform, ID2D1GeometrySink *sink)
{
    D2D_MATRIX_3X2_F m = geometry->transform;

    if (transform)
        d2d_matrix_multiply(&m, transform);
    d2d_geometry_stream(geometry->u.transformed.src_geometry, &m, sink);
}

static const struct d2d_geometry_ops d2d_transformed_geometry_ops =
{
    .stream = d2d_transformed_geometry_stream,
};

void d2d_transformed_geometry_init(struct d2d_geometry *geometry, ID2D1Factory *factory,
        ID2D1Geometry *src_geometry, const D2D_MATRIX_3X2_F *transform)
{
    struct d2d_geometry *src_impl;
    D2D_MATRIX_3X2_F g;

    src_impl = unsafe_impl_from_ID2D1Geometry(src_geometry);

    g = src_impl->transform;
    d2d_matrix_multiply(&g, transform);
    d2d_geometry_init(geometry, factory, &g, (ID2D1GeometryVtbl *)&d2d_transformed_geometry_vtbl,
            &d2d_transformed_geometry_ops);
    ID2D1Geometry_AddRef(geometry->u.transformed.src_geometry = src_geometry);
    geometry->u.transformed.transform = *transform;
    geometry->fill = src_impl->fill;
    geometry->outline = src_impl->outline;
}

static inline struct d2d_geometry *impl_from_ID2D1GeometryGroup(ID2D1GeometryGroup *iface)
{
    return CONTAINING_RECORD(iface, struct d2d_geometry, ID2D1Geometry_iface);
}

static HRESULT STDMETHODCALLTYPE d2d_geometry_group_QueryInterface(ID2D1GeometryGroup *iface,
        REFIID iid, void **out)
{
    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (IsEqualGUID(iid, &IID_ID2D1GeometryGroup)
            || IsEqualGUID(iid, &IID_ID2D1Geometry)
            || IsEqualGUID(iid, &IID_ID2D1Resource)
            || IsEqualGUID(iid, &IID_IUnknown))
    {
        ID2D1GeometryGroup_AddRef(iface);
        *out = iface;
        return S_OK;
    }

    WARN("%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid(iid));

    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE d2d_geometry_group_AddRef(ID2D1GeometryGroup *iface)
{
    struct d2d_geometry *geometry = impl_from_ID2D1GeometryGroup(iface);
    ULONG refcount = InterlockedIncrement(&geometry->refcount);

    TRACE("%p increasing refcount to %lu.\n", iface, refcount);

    return refcount;
}

static ULONG STDMETHODCALLTYPE d2d_geometry_group_Release(ID2D1GeometryGroup *iface)
{
    struct d2d_geometry *geometry = impl_from_ID2D1GeometryGroup(iface);
    ULONG refcount = InterlockedDecrement(&geometry->refcount);
    unsigned int i;

    TRACE("%p decreasing refcount to %lu.\n", iface, refcount);

    if (!refcount)
    {
        for (i = 0; i < geometry->u.group.geometry_count; ++i)
            ID2D1Geometry_Release(geometry->u.group.src_geometries[i]);
        ID2D1PathGeometry_Release(geometry->u.group.path);
        free(geometry->u.group.src_geometries);
        memset(&geometry->outline, 0, sizeof(geometry->outline));
        memset(&geometry->fill, 0, sizeof(geometry->fill));
        d2d_geometry_cleanup(geometry);
        free(geometry);
    }

    return refcount;
}

static void STDMETHODCALLTYPE d2d_geometry_group_GetFactory(ID2D1GeometryGroup *iface,
        ID2D1Factory **factory)
{
    struct d2d_geometry *geometry = impl_from_ID2D1GeometryGroup(iface);

    TRACE("iface %p, factory %p.\n", iface, factory);

    ID2D1Factory_AddRef(*factory = geometry->factory);
}

static HRESULT STDMETHODCALLTYPE d2d_geometry_group_GetBounds(ID2D1GeometryGroup *iface,
        const D2D1_MATRIX_3X2_F *transform, D2D1_RECT_F *bounds)
{
    struct d2d_geometry *geometry = impl_from_ID2D1GeometryGroup(iface);

    TRACE("iface %p, transform %p, bounds %p.\n", iface, transform, bounds);

    return ID2D1PathGeometry_GetBounds(geometry->u.group.path, transform, bounds);
}

static HRESULT STDMETHODCALLTYPE d2d_geometry_group_GetWidenedBounds(ID2D1GeometryGroup *iface,
        float stroke_width, ID2D1StrokeStyle *stroke_style, const D2D1_MATRIX_3X2_F *transform,
        float tolerance, D2D1_RECT_F *bounds)
{
    struct d2d_geometry *geometry = impl_from_ID2D1GeometryGroup(iface);

    TRACE("iface %p, stroke_width %.8e, stroke_style %p, transform %p, tolerance %.8e, bounds %p.\n",
            iface, stroke_width, stroke_style, transform, tolerance, bounds);

    return ID2D1PathGeometry_GetWidenedBounds(geometry->u.group.path, stroke_width, stroke_style, transform,
            tolerance, bounds);
}

static HRESULT STDMETHODCALLTYPE d2d_geometry_group_StrokeContainsPoint(ID2D1GeometryGroup *iface,
        D2D1_POINT_2F point, float stroke_width, ID2D1StrokeStyle *stroke_style, const D2D1_MATRIX_3X2_F *transform,
        float tolerance, BOOL *contains)
{
    struct d2d_geometry *geometry = impl_from_ID2D1GeometryGroup(iface);

    TRACE("iface %p, point %s, stroke_width %.8e, stroke_style %p, transform %p, tolerance %.8e, contains %p.\n",
            iface, debug_d2d_point_2f(&point), stroke_width, stroke_style, transform, tolerance, contains);

    return ID2D1PathGeometry_StrokeContainsPoint(geometry->u.group.path, point, stroke_width,
            stroke_style, transform, tolerance, contains);
}

static HRESULT STDMETHODCALLTYPE d2d_geometry_group_FillContainsPoint(ID2D1GeometryGroup *iface,
        D2D1_POINT_2F point, const D2D1_MATRIX_3X2_F *transform, float tolerance, BOOL *contains)
{
    struct d2d_geometry *geometry = impl_from_ID2D1GeometryGroup(iface);

    TRACE("iface %p, point %s, transform %p, tolerance %.8e, contains %p.\n",
            iface, debug_d2d_point_2f(&point), transform, tolerance, contains);

    return ID2D1PathGeometry_FillContainsPoint(geometry->u.group.path, point, transform, tolerance, contains);
}

static HRESULT STDMETHODCALLTYPE d2d_geometry_group_CompareWithGeometry(ID2D1GeometryGroup *iface,
        ID2D1Geometry *geometry2, const D2D1_MATRIX_3X2_F *transform, float tolerance, D2D1_GEOMETRY_RELATION *relation)
{
    struct d2d_geometry *geometry = impl_from_ID2D1GeometryGroup(iface);

    TRACE("iface %p, geometry %p, transform %p, tolerance %.8e, relation %p.\n",
            iface, geometry2, transform, tolerance, relation);

    return ID2D1PathGeometry_CompareWithGeometry(geometry->u.group.path, geometry2, transform, tolerance, relation);
}

static HRESULT STDMETHODCALLTYPE d2d_geometry_group_Simplify(ID2D1GeometryGroup *iface,
        D2D1_GEOMETRY_SIMPLIFICATION_OPTION option, const D2D1_MATRIX_3X2_F *transform, float tolerance,
        ID2D1SimplifiedGeometrySink *sink)
{
    struct d2d_geometry *geometry = impl_from_ID2D1GeometryGroup(iface);

    TRACE("iface %p, option %#x, transform %p, tolerance %.8e, sink %p.\n",
            iface, option, transform, tolerance, sink);

    return ID2D1PathGeometry_Simplify(geometry->u.group.path, option, transform, tolerance, sink);
}

static HRESULT STDMETHODCALLTYPE d2d_geometry_group_Tessellate(ID2D1GeometryGroup *iface,
        const D2D1_MATRIX_3X2_F *transform, float tolerance, ID2D1TessellationSink *sink)
{
    struct d2d_geometry *geometry = impl_from_ID2D1GeometryGroup(iface);

    TRACE("iface %p, transform %p, tolerance %.8e, sink %p.\n", iface, transform, tolerance, sink);

    return ID2D1PathGeometry_Tessellate(geometry->u.group.path, transform, tolerance, sink);
}

static HRESULT STDMETHODCALLTYPE d2d_geometry_group_CombineWithGeometry(ID2D1GeometryGroup *iface,
        ID2D1Geometry *geometry2, D2D1_COMBINE_MODE combine_mode, const D2D1_MATRIX_3X2_F *transform,
        float tolerance, ID2D1SimplifiedGeometrySink *sink)
{
    struct d2d_geometry *geometry = impl_from_ID2D1GeometryGroup(iface);

    TRACE("iface %p, geometry %p, combine_mode %#x, transform %p, tolerance %.8e, sink %p.\n",
            iface, geometry2, combine_mode, transform, tolerance, sink);

    return ID2D1PathGeometry_CombineWithGeometry(geometry->u.group.path, geometry2, combine_mode,
            transform, tolerance, sink);
}

static HRESULT STDMETHODCALLTYPE d2d_geometry_group_Outline(ID2D1GeometryGroup *iface,
        const D2D1_MATRIX_3X2_F *transform, float tolerance, ID2D1SimplifiedGeometrySink *sink)
{
    struct d2d_geometry *geometry = impl_from_ID2D1GeometryGroup(iface);

    TRACE("iface %p, transform %p, tolerance %.8e, sink %p.\n", iface, transform, tolerance, sink);

    return ID2D1PathGeometry_Outline(geometry->u.group.path, transform, tolerance, sink);
}

static HRESULT STDMETHODCALLTYPE d2d_geometry_group_ComputeArea(ID2D1GeometryGroup *iface,
        const D2D1_MATRIX_3X2_F *transform, float tolerance, float *area)
{
    struct d2d_geometry *geometry = impl_from_ID2D1GeometryGroup(iface);

    TRACE("iface %p, transform %p, tolerance %.8e, area %p.\n", iface, transform, tolerance, area);

    return ID2D1PathGeometry_ComputeArea(geometry->u.group.path, transform, tolerance, area);
}

static HRESULT STDMETHODCALLTYPE d2d_geometry_group_ComputeLength(ID2D1GeometryGroup *iface,
        const D2D1_MATRIX_3X2_F *transform, float tolerance, float *length)
{
    struct d2d_geometry *geometry = impl_from_ID2D1GeometryGroup(iface);

    TRACE("iface %p, transform %p, tolerance %.8e, length %p.\n", iface, transform, tolerance, length);

    return ID2D1PathGeometry_ComputeLength(geometry->u.group.path, transform, tolerance, length);
}

static HRESULT STDMETHODCALLTYPE d2d_geometry_group_ComputePointAtLength(ID2D1GeometryGroup *iface,
        float length, const D2D1_MATRIX_3X2_F *transform, float tolerance, D2D1_POINT_2F *point,
        D2D1_POINT_2F *tangent)
{
    struct d2d_geometry *geometry = impl_from_ID2D1GeometryGroup(iface);

    TRACE("iface %p, length %.8e, transform %p, tolerance %.8e, point %p, tangent %p.\n",
            iface, length, transform, tolerance, point, tangent);

    return ID2D1PathGeometry_ComputePointAtLength(geometry->u.group.path, length, transform, tolerance,
            point, tangent);
}

static HRESULT STDMETHODCALLTYPE d2d_geometry_group_Widen(ID2D1GeometryGroup *iface, float stroke_width,
        ID2D1StrokeStyle *stroke_style, const D2D1_MATRIX_3X2_F *transform, float tolerance,
        ID2D1SimplifiedGeometrySink *sink)
{
    struct d2d_geometry *geometry = impl_from_ID2D1GeometryGroup(iface);

    TRACE("iface %p, stroke_width %.8e, stroke_style %p, transform %p, tolerance %.8e, sink %p.\n",
            iface, stroke_width, stroke_style, transform, tolerance, sink);

    return ID2D1PathGeometry_Widen(geometry->u.group.path, stroke_width, stroke_style, transform,
            tolerance, sink);
}

static D2D1_FILL_MODE STDMETHODCALLTYPE d2d_geometry_group_GetFillMode(ID2D1GeometryGroup *iface)
{
    struct d2d_geometry *geometry = impl_from_ID2D1GeometryGroup(iface);

    TRACE("iface %p.\n", iface);

    return geometry->u.group.fill_mode;
}

static UINT32 STDMETHODCALLTYPE d2d_geometry_group_GetSourceGeometryCount(ID2D1GeometryGroup *iface)
{
    struct d2d_geometry *geometry = impl_from_ID2D1GeometryGroup(iface);

    TRACE("iface %p.\n", iface);

    return geometry->u.group.geometry_count;
}

static void STDMETHODCALLTYPE d2d_geometry_group_GetSourceGeometries(ID2D1GeometryGroup *iface,
        ID2D1Geometry **geometries, UINT32 geometry_count)
{
    struct d2d_geometry *geometry = impl_from_ID2D1GeometryGroup(iface);
    unsigned int i;

    TRACE("iface %p, geometries %p, geometry_count %u.\n", iface, geometries, geometry_count);

    geometry_count = min(geometry_count, geometry->u.group.geometry_count);
    for (i = 0; i < geometry_count; ++i)
        ID2D1Geometry_AddRef(geometries[i] = geometry->u.group.src_geometries[i]);
}

static const struct ID2D1GeometryGroupVtbl d2d_geometry_group_vtbl =
{
    d2d_geometry_group_QueryInterface,
    d2d_geometry_group_AddRef,
    d2d_geometry_group_Release,
    d2d_geometry_group_GetFactory,
    d2d_geometry_group_GetBounds,
    d2d_geometry_group_GetWidenedBounds,
    d2d_geometry_group_StrokeContainsPoint,
    d2d_geometry_group_FillContainsPoint,
    d2d_geometry_group_CompareWithGeometry,
    d2d_geometry_group_Simplify,
    d2d_geometry_group_Tessellate,
    d2d_geometry_group_CombineWithGeometry,
    d2d_geometry_group_Outline,
    d2d_geometry_group_ComputeArea,
    d2d_geometry_group_ComputeLength,
    d2d_geometry_group_ComputePointAtLength,
    d2d_geometry_group_Widen,
    d2d_geometry_group_GetFillMode,
    d2d_geometry_group_GetSourceGeometryCount,
    d2d_geometry_group_GetSourceGeometries,
};

static void d2d_geometry_group_stream(struct d2d_geometry *geometry,
        const D2D_MATRIX_3X2_F *transform, ID2D1GeometrySink *sink)
{
    d2d_geometry_stream((ID2D1Geometry *)geometry->u.group.path, transform, sink);
}

static const struct d2d_geometry_ops d2d_geometry_group_ops =
{
    .stream = d2d_geometry_group_stream,
};

HRESULT d2d_geometry_group_init(struct d2d_geometry *geometry, ID2D1Factory *factory,
        D2D1_FILL_MODE fill_mode, ID2D1Geometry **geometries, unsigned int geometry_count)
{
    ID2D1GeometrySink *sink;
    unsigned int i;
    HRESULT hr;

    d2d_geometry_init(geometry, factory, &identity, (ID2D1GeometryVtbl *)&d2d_geometry_group_vtbl,
            &d2d_geometry_group_ops);

    if (!(geometry->u.group.src_geometries = calloc(geometry_count, sizeof(*geometries))))
    {
        d2d_geometry_cleanup(geometry);
        return E_OUTOFMEMORY;
    }

    for (i = 0; i < geometry_count; ++i)
    {
        ID2D1Geometry_AddRef(geometry->u.group.src_geometries[i] = geometries[i]);
    }
    geometry->u.group.geometry_count = geometry_count;
    geometry->u.group.fill_mode = fill_mode;

    if (FAILED(hr = ID2D1Factory_CreatePathGeometry(factory, &geometry->u.group.path)))
    {
        d2d_geometry_cleanup(geometry);
        return hr;
    }

    if (SUCCEEDED(hr = ID2D1PathGeometry_Open(geometry->u.group.path, &sink)))
    {
        ID2D1GeometrySink_SetFillMode(sink, fill_mode);
        for (i = 0; i < geometry_count; ++i)
        {
            ID2D1GeometrySink_SetSegmentFlags(sink, 0);
            d2d_geometry_stream(geometries[i], NULL, sink);
        }
        hr = ID2D1GeometrySink_Close(sink);
        ID2D1GeometrySink_Release(sink);
    }

    if (SUCCEEDED(hr))
    {
        struct d2d_geometry *path_impl = unsafe_impl_from_ID2D1Geometry((ID2D1Geometry *)geometry->u.group.path);

        geometry->fill = path_impl->fill;
        geometry->outline = path_impl->outline;
    }

    if (FAILED(hr))
    {
        d2d_geometry_cleanup(geometry);
        ID2D1PathGeometry_Release(geometry->u.group.path);
    }

    return hr;
}

static CRITICAL_SECTION d2d_lazy_cs;
static CRITICAL_SECTION_DEBUG d2d_lazy_cs_debug =
{
    0, 0, &d2d_lazy_cs,
    { &d2d_lazy_cs_debug.ProcessLocksList, &d2d_lazy_cs_debug.ProcessLocksList },
      0, 0, { (DWORD_PTR)(__FILE__ ": d2d_lazy_cs") }
};
static CRITICAL_SECTION d2d_lazy_cs = { &d2d_lazy_cs_debug, -1, 0, 0, 0, 0 };

/* One pass of Sutherland-Hodgman: the part of the closed polygon "in" on one
 * side of a vertical (x = limit) or horizontal (y = limit) line, "greater"
 * saying which side. A vertex on the line is inside. Writes at most 2 * count
 * points. */
static size_t d2d_polygon_clip_line(const D2D1_POINT_2F *in, size_t count, D2D1_POINT_2F *out,
        BOOL vertical, float limit, BOOL greater)
{
    const D2D1_POINT_2F *prev = &in[count - 1];
    float prev_c = vertical ? prev->x : prev->y;
    BOOL prev_in = greater ? prev_c >= limit : prev_c <= limit;
    size_t i, n = 0;

    for (i = 0; i < count; ++i)
    {
        const D2D1_POINT_2F *cur = &in[i];
        float cur_c = vertical ? cur->x : cur->y;
        BOOL cur_in = greater ? cur_c >= limit : cur_c <= limit;

        if (cur_in != prev_in)
        {
            /* The crossing, put exactly on the line. */
            double t = (limit - prev_c) / ((double)cur_c - prev_c);
            D2D1_POINT_2F p;

            if (vertical)
            {
                p.x = limit;
                p.y = prev->y + (float)(t * ((double)cur->y - prev->y));
            }
            else
            {
                p.x = prev->x + (float)(t * ((double)cur->x - prev->x));
                p.y = limit;
            }
            if (isfinite(p.x) && isfinite(p.y))
                out[n++] = p;
        }
        if (cur_in)
            out[n++] = *cur;

        prev = cur;
        prev_c = cur_c;
        prev_in = cur_in;
    }

    return n;
}

static void d2d_fill_free_triangles(struct d2d_fill *fill)
{
    free(fill->faces);
    free(fill->vertices);
    fill->faces = NULL;
    fill->faces_size = 0;
    fill->face_count = 0;
    fill->vertices = NULL;
    fill->vertex_count = 0;
}

/* Tessellate the part of the path within clip: the figures are clipped to it
 * into a scratch path geometry, which goes through the steps Close() takes for
 * a path. Outside the clip the result is wrong (the clipped figures run along
 * the sides of the clip), inside it is the fill of the path, because the sides
 * enclose no area. */
static HRESULT d2d_path_geometry_tessellate_clipped(struct d2d_geometry *geometry, const D2D1_RECT_F *clip)
{
    struct d2d_geometry tmp = {0};
    D2D1_POINT_2F *buf[2] = {NULL, NULL};
    size_t buf_size[2] = {0, 0}, i;
    HRESULT hr = E_OUTOFMEMORY;

    tmp.u.path.fill_mode = geometry->u.path.fill_mode;
    if (!(tmp.u.path.figures = calloc(geometry->u.path.figure_count, sizeof(*tmp.u.path.figures))))
        goto done;
    tmp.u.path.figures_size = geometry->u.path.figure_count;

    for (i = 0; i < geometry->u.path.figure_count; ++i)
    {
        static const struct { BOOL vertical, greater; } side[4] = {{TRUE, TRUE}, {TRUE, FALSE}, {FALSE, TRUE}, {FALSE, FALSE}};
        const struct d2d_figure *src = &geometry->u.path.figures[i];
        size_t count = src->vertex_count, n, m, k;
        struct d2d_figure *dst;
        D2D1_POINT_2F *swap;

        /* The last vertex of a figure that ends where it started repeats the first. */
        if (count && src->vertex_types[count - 1] == D2D_VERTEX_TYPE_END)
            --count;
        if (count < 3 || !d2d_rect_check_overlap(&src->bounds, clip))
            continue;

        if (!d2d_array_reserve((void **)&buf[0], &buf_size[0], count, sizeof(**buf)))
            goto done;
        memcpy(buf[0], src->vertices, count * sizeof(**buf));
        n = count;
        for (k = 0; k < 4 && n >= 3; ++k)
        {
            float limit = k == 0 ? clip->left : k == 1 ? clip->right : k == 2 ? clip->top : clip->bottom;

            if (!d2d_array_reserve((void **)&buf[1], &buf_size[1], 2 * n, sizeof(**buf)))
                goto done;
            n = d2d_polygon_clip_line(buf[0], n, buf[1], side[k].vertical, limit, side[k].greater);
            swap = buf[0];
            buf[0] = buf[1];
            buf[1] = swap;
            m = buf_size[0];
            buf_size[0] = buf_size[1];
            buf_size[1] = m;
        }
        if (n < 3)
            continue;

        /* Points that coincide with their predecessor (a vertex on a side of the
         * clip next to its crossing) would make segments of zero length. */
        for (k = 0, m = 0; k < n; ++k)
        {
            if (!m || memcmp(&buf[0][m - 1], &buf[0][k], sizeof(**buf)))
                buf[0][m++] = buf[0][k];
        }
        while (m > 1 && !memcmp(&buf[0][m - 1], &buf[0][0], sizeof(**buf)))
            --m;
        if ((n = m) < 3)
            continue;

        dst = &tmp.u.path.figures[tmp.u.path.figure_count++];
        if (!(dst->vertices = malloc(n * sizeof(*dst->vertices)))
                || !(dst->vertex_types = malloc(n * sizeof(*dst->vertex_types))))
            goto done;
        memcpy(dst->vertices, buf[0], n * sizeof(*dst->vertices));
        dst->vertices_size = dst->vertex_types_size = dst->vertex_count = n;
        dst->flags = src->flags;
        dst->bounds.left = dst->bounds.top = FLT_MAX;
        dst->bounds.right = dst->bounds.bottom = -FLT_MAX;
        for (k = 0; k < n; ++k)
        {
            dst->vertex_types[k] = D2D_VERTEX_TYPE_LINE;
            d2d_rect_expand(&dst->bounds, &dst->vertices[k]);
        }
    }

    d2d_path_geometry_remove_collinear_vertices(&tmp);
    /* No curves, so there is nothing for d2d_geometry_resolve_beziers() to do. */
    if (!d2d_geometry_intersect_self(&tmp, FALSE))
        goto done;
    if (FAILED(hr = d2d_path_geometry_triangulate(&tmp)))
        goto done;

    geometry->fill = tmp.fill;
    memset(&tmp.fill, 0, sizeof(tmp.fill));
    hr = S_OK;

done:
    free(buf[0]);
    free(buf[1]);
    d2d_fill_free_triangles(&tmp.fill);
    d2d_path_geometry_free_figures(&tmp);
    return hr;
}

static BOOL d2d_rect_contains(const D2D1_RECT_F *outer, const D2D1_RECT_F *inner)
{
    return outer->left <= inner->left && outer->top <= inner->top
            && outer->right >= inner->right && outer->bottom >= inner->bottom;
}

/* Make the fill of a path whose tessellation Close() left to the first fill
 * cover clip, or the whole path for a NULL clip. */
static void d2d_path_geometry_fill_ensure(struct d2d_geometry *geometry, const D2D1_RECT_F *clip)
{
    D2D1_RECT_F bounds = {FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX};
    BOOL whole = TRUE;
    HRESULT hr;
    size_t i;

    if (clip)
    {
        for (i = 0; i < geometry->u.path.figure_count; ++i)
            d2d_rect_union(&bounds, &geometry->u.path.figures[i].bounds);
        whole = d2d_rect_contains(clip, &bounds);
    }

    if (geometry->u.path.lazy_fill.valid && (geometry->u.path.lazy_fill.whole
            || (!whole && d2d_rect_contains(&geometry->u.path.lazy_fill.clip, clip))))
        return;

    d2d_fill_free_triangles(&geometry->fill);
    if (whole)
    {
        hr = E_OUTOFMEMORY;
        if (d2d_geometry_intersect_self(geometry, FALSE) && SUCCEEDED(hr = d2d_geometry_resolve_beziers(geometry)))
            hr = d2d_path_geometry_triangulate(geometry);
    }
    else
    {
        hr = d2d_path_geometry_tessellate_clipped(geometry, clip);
    }

    if (FAILED(hr))
    {
        WARN("Failed to tessellate path %p%s, hr %#lx.\n", geometry, whole ? "" : " clipped", hr);
        d2d_fill_free_triangles(&geometry->fill);
    }
    else if (whole)
    {
        TRACE("Path %p tessellated whole, %Iu vertices, %Iu faces.\n", geometry,
                geometry->fill.vertex_count, geometry->fill.face_count);
    }
    else
    {
        TRACE("Path %p tessellated within %s, %Iu vertices, %Iu faces.\n", geometry,
                debug_d2d_rect_f(clip), geometry->fill.vertex_count, geometry->fill.face_count);
    }

    geometry->u.path.lazy_fill.valid = TRUE;
    geometry->u.path.lazy_fill.whole = whole;
    if (!whole)
        geometry->u.path.lazy_fill.clip = *clip;
}

/* The geometry whose fill and outline a geometry draws: transformed and group
 * geometries draw those of the path they wrap. */
static struct d2d_geometry *d2d_geometry_data_owner(const struct d2d_geometry *geometry)
{
    /* The fill and the outline are caches that the first draw completes; the
     * geometry itself does not change. */
    struct d2d_geometry *g = (struct d2d_geometry *)geometry;

    for (;;)
    {
        if (g->ops == &d2d_transformed_geometry_ops)
            g = unsafe_impl_from_ID2D1Geometry(g->u.transformed.src_geometry);
        else if (g->ops == &d2d_geometry_group_ops)
            g = unsafe_impl_from_ID2D1Geometry((ID2D1Geometry *)g->u.group.path);
        else
            return g;
    }
}

static BOOL d2d_geometry_fill_is_deferred(const struct d2d_geometry *owner)
{
    return owner->ops == &d2d_path_geometry_ops && owner->u.path.lazy_fill.deferred;
}

/* The fill of a geometry, complete within clip (geometry space of the path it
 * draws) or, for a NULL clip, for the whole geometry. Held until
 * d2d_geometry_release_fill(). */
const struct d2d_fill *d2d_geometry_acquire_fill(const struct d2d_geometry *geometry, const D2D1_RECT_F *clip)
{
    struct d2d_geometry *owner = d2d_geometry_data_owner(geometry);

    if (!d2d_geometry_fill_is_deferred(owner))
        return &geometry->fill;

    EnterCriticalSection(&d2d_lazy_cs);
    d2d_path_geometry_fill_ensure(owner, clip);
    return &owner->fill;
}

void d2d_geometry_release_fill(const struct d2d_geometry *geometry)
{
    if (d2d_geometry_fill_is_deferred(d2d_geometry_data_owner(geometry)))
        LeaveCriticalSection(&d2d_lazy_cs);
}

/* Whether the fill is at most two triangles, a rectangle at most. */
BOOL d2d_geometry_fill_is_simple(const struct d2d_geometry *geometry)
{
    return !d2d_geometry_fill_is_deferred(d2d_geometry_data_owner(geometry)) && geometry->fill.face_count <= 2;
}

/* Whether the fill held since d2d_geometry_acquire_fill() stays as it is for
 * the life of the geometry. It does unless it is the part of a large path
 * within a clip, which the next fill with another clip replaces. */
BOOL d2d_geometry_fill_is_final(const struct d2d_geometry *geometry)
{
    const struct d2d_geometry *owner = d2d_geometry_data_owner(geometry);

    return !d2d_geometry_fill_is_deferred(owner) || (owner->u.path.lazy_fill.valid && owner->u.path.lazy_fill.whole);
}

/* Build the outline EndFigure() left to the first stroke: every figure, as
 * EndFigure() would have. */
static void d2d_path_geometry_outline_ensure(struct d2d_geometry *geometry)
{
    size_t i;

    if (geometry->u.path.lazy_outline.valid)
        return;

    for (i = 0; i < geometry->u.path.figure_count; ++i)
    {
        struct d2d_figure *figure = &geometry->u.path.figures[i];

        if (!d2d_geometry_add_figure_outline(geometry, figure,
                figure->flags & D2D_FIGURE_FLAG_CLOSED ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN))
        {
            WARN("Failed to build the outline of path %p.\n", geometry);
            d2d_outline_free(&geometry->outline);
            break;
        }
    }
    TRACE("Path %p outlined, %Iu vertices, %Iu faces.\n", geometry,
            geometry->outline.vertex_count, geometry->outline.face_count);
    geometry->u.path.lazy_outline.valid = TRUE;
}

static BOOL d2d_geometry_outline_is_deferred(const struct d2d_geometry *owner)
{
    return owner->ops == &d2d_path_geometry_ops && owner->u.path.lazy_outline.deferred;
}

/* The outline of a geometry, held until d2d_geometry_release_outline(). */
const struct d2d_outline *d2d_geometry_acquire_outline(const struct d2d_geometry *geometry)
{
    struct d2d_geometry *owner = d2d_geometry_data_owner(geometry);

    if (!d2d_geometry_outline_is_deferred(owner))
        return &geometry->outline;

    EnterCriticalSection(&d2d_lazy_cs);
    d2d_path_geometry_outline_ensure(owner);
    return &owner->outline;
}

void d2d_geometry_release_outline(const struct d2d_geometry *geometry)
{
    if (d2d_geometry_outline_is_deferred(d2d_geometry_data_owner(geometry)))
        LeaveCriticalSection(&d2d_lazy_cs);
}

/* Dashed strokes. The figures are cut into dash pieces along their arc length,
 * measured through "metric": geometry space for a normal stroke, device space
 * for a fixed or hairline one, with the pattern in multiples of the width that
 * applies there. Each piece goes into a scratch outline with the joins it
 * crosses. Windows gives the ends of a piece the start or end cap where they
 * are an end of an open figure and the dash cap everywhere else, draws dashes
 * of length zero (dots) only through their caps. The start point of a closed
 * figure ends the dashes there with dash caps; only a single dash all around
 * the figure is joined there. Measured against Windows 10 with
 * projects/d2d1-dash-449 (workspace). */
#define D2D_DASH_QUAD_STEPS 16
#define D2D_DASH_MAX_INTERVALS 100000

struct d2d_dash_segment
{
    D2D1_POINT_2F p0, c, p1;
    BOOL quad;
    float start, length;
    float table[D2D_DASH_QUAD_STEPS + 1];
};

struct d2d_dash_piece
{
    D2D1_POINT_2F p0, c, p1;
    BOOL quad;
};

struct d2d_dash_interval
{
    float a, b;
};

struct d2d_dash_context
{
    struct d2d_geometry *outline;
    D2D1_MATRIX_3X2_F metric;
    const struct d2d_dash_pattern *pattern;

    struct d2d_dash_segment *segments;
    size_t segments_size, segment_count;
    float length;

    struct d2d_dash_piece *pieces;
    size_t pieces_size, piece_count;

    struct d2d_dash_interval *intervals;
    size_t intervals_size, interval_count;
};

static float d2d_dash_metric_length(const D2D1_MATRIX_3X2_F *m, const D2D1_POINT_2F *a, const D2D1_POINT_2F *b)
{
    float dx = b->x - a->x, dy = b->y - a->y;
    float x = m->_11 * dx + m->_21 * dy, y = m->_12 * dx + m->_22 * dy;

    return sqrtf(x * x + y * y);
}

static BOOL d2d_dash_add_segment(struct d2d_dash_context *ctx, const D2D1_POINT_2F *p0,
        const D2D1_POINT_2F *c, const D2D1_POINT_2F *p1)
{
    struct d2d_dash_segment *s;
    D2D1_POINT_2F prev, p;
    unsigned int i;

    if (!d2d_array_reserve((void **)&ctx->segments, &ctx->segments_size,
            ctx->segment_count + 1, sizeof(*ctx->segments)))
        return FALSE;
    s = &ctx->segments[ctx->segment_count];
    s->p0 = *p0;
    s->p1 = *p1;
    if ((s->quad = !!c))
    {
        s->c = *c;
        s->table[0] = 0.0f;
        prev = *p0;
        for (i = 1; i <= D2D_DASH_QUAD_STEPS; ++i)
        {
            d2d_point_calculate_bezier(&p, p0, c, p1, (float)i / D2D_DASH_QUAD_STEPS);
            s->table[i] = s->table[i - 1] + d2d_dash_metric_length(&ctx->metric, &prev, &p);
            prev = p;
        }
        s->length = s->table[D2D_DASH_QUAD_STEPS];
    }
    else
    {
        s->c = *p0;
        s->length = d2d_dash_metric_length(&ctx->metric, p0, p1);
    }

    /* Segments of length zero carry no part of the pattern. */
    if (!(s->length > 0.0f))
        return TRUE;
    s->start = ctx->length;
    ctx->length += s->length;
    ++ctx->segment_count;
    return TRUE;
}

/* The curve parameter at arc length u into the segment. */
static float d2d_dash_segment_t(const struct d2d_dash_segment *s, float u)
{
    unsigned int i;
    float d;

    if (u <= 0.0f)
        return 0.0f;
    if (u >= s->length)
        return 1.0f;
    if (!s->quad)
        return u / s->length;

    for (i = 1; i < D2D_DASH_QUAD_STEPS && s->table[i] < u; ++i);
    d = s->table[i] - s->table[i - 1];
    return (i - 1 + (d > 0.0f ? (u - s->table[i - 1]) / d : 0.0f)) / D2D_DASH_QUAD_STEPS;
}

/* The polar form of the quadratic: f(t, t) is the point at t, f(t0, t1) the
 * control point of the piece between t0 and t1. */
static void d2d_dash_quad_blossom(D2D1_POINT_2F *out, const struct d2d_dash_segment *s, float a, float b)
{
    float w0 = (1.0f - a) * (1.0f - b), w1 = a * (1.0f - b) + b * (1.0f - a), w2 = a * b;

    out->x = w0 * s->p0.x + w1 * s->c.x + w2 * s->p1.x;
    out->y = w0 * s->p0.y + w1 * s->c.y + w2 * s->p1.y;
}

static void d2d_dash_segment_point(const struct d2d_dash_segment *s, float t, D2D1_POINT_2F *p, D2D1_POINT_2F *tangent)
{
    if (!s->quad)
    {
        d2d_point_lerp(p, &s->p0, &s->p1, t);
        d2d_point_subtract(tangent, &s->p1, &s->p0);
    }
    else
    {
        d2d_point_calculate_bezier(p, &s->p0, &s->c, &s->p1, t);
        tangent->x = (1.0f - t) * (s->c.x - s->p0.x) + t * (s->p1.x - s->c.x);
        tangent->y = (1.0f - t) * (s->c.y - s->p0.y) + t * (s->p1.y - s->c.y);
        if (d2d_point_dot(tangent, tangent) < 1e-12f)
            d2d_point_subtract(tangent, &s->p1, &s->p0);
    }
    d2d_point_normalise(tangent);
}

/* The direction a piece leaves its start point in, and the one it arrives at
 * its end point in. */
static void d2d_dash_piece_out_dir(const struct d2d_dash_piece *piece, D2D1_POINT_2F *dir)
{
    d2d_point_subtract(dir, piece->quad ? &piece->c : &piece->p1, &piece->p0);
    if (d2d_point_dot(dir, dir) < 1e-12f)
        d2d_point_subtract(dir, &piece->p1, &piece->p0);
    d2d_point_normalise(dir);
}

static void d2d_dash_piece_in_dir(const struct d2d_dash_piece *piece, D2D1_POINT_2F *dir)
{
    d2d_point_subtract(dir, &piece->p1, piece->quad ? &piece->c : &piece->p0);
    if (d2d_point_dot(dir, dir) < 1e-12f)
        d2d_point_subtract(dir, &piece->p1, &piece->p0);
    d2d_point_normalise(dir);
}

/* Append the part of the figure between the arc lengths a and b. */
static BOOL d2d_dash_collect(struct d2d_dash_context *ctx, float a, float b)
{
    struct d2d_dash_piece *piece;
    float s0, s1, t0, t1;
    size_t i;

    for (i = 0; i < ctx->segment_count; ++i)
    {
        const struct d2d_dash_segment *s = &ctx->segments[i];

        s0 = s->start;
        s1 = s0 + s->length;
        if (s1 <= a)
            continue;
        if (s0 >= b)
            break;

        t0 = d2d_dash_segment_t(s, max(a, s0) - s0);
        t1 = d2d_dash_segment_t(s, min(b, s1) - s0);
        if (!(t1 > t0))
            continue;

        if (!d2d_array_reserve((void **)&ctx->pieces, &ctx->pieces_size,
                ctx->piece_count + 1, sizeof(*ctx->pieces)))
            return FALSE;
        piece = &ctx->pieces[ctx->piece_count++];
        if ((piece->quad = s->quad))
        {
            d2d_dash_quad_blossom(&piece->p0, s, t0, t0);
            d2d_dash_quad_blossom(&piece->c, s, t0, t1);
            d2d_dash_quad_blossom(&piece->p1, s, t1, t1);
        }
        else
        {
            d2d_point_lerp(&piece->p0, &s->p0, &s->p1, t0);
            d2d_point_lerp(&piece->p1, &s->p0, &s->p1, t1);
            piece->c = piece->p0;
        }
    }

    return TRUE;
}

/* A dash of length zero is only its two caps, back to back on the tangent. */
static BOOL d2d_dash_emit_dot(struct d2d_dash_context *ctx, const D2D1_POINT_2F *p,
        const D2D1_POINT_2F *tangent, BOOL start_is_figure_end, BOOL end_is_figure_end)
{
    D2D1_POINT_2F outward = {-tangent->x, -tangent->y};

    return d2d_geometry_outline_add_cap(ctx->outline, p, &outward, TRUE, !start_is_figure_end)
            && d2d_geometry_outline_add_cap(ctx->outline, p, tangent, FALSE, !end_is_figure_end);
}

static BOOL d2d_dash_emit_dot_at(struct d2d_dash_context *ctx, float s,
        BOOL start_is_figure_end, BOOL end_is_figure_end)
{
    const struct d2d_dash_segment *seg = NULL;
    D2D1_POINT_2F p, tangent;
    size_t i;

    for (i = 0; i < ctx->segment_count; ++i)
    {
        seg = &ctx->segments[i];
        if (s < seg->start + seg->length)
            break;
    }
    if (!seg)
        return TRUE;

    d2d_dash_segment_point(seg, d2d_dash_segment_t(seg, s - seg->start), &p, &tangent);
    return d2d_dash_emit_dot(ctx, &p, &tangent, start_is_figure_end, end_is_figure_end);
}

/* Tessellate the collected pieces as one dash: the joins between them, and
 * either the caps at both ends or, for a dash all around a closed figure, the
 * join at the start point. */
static BOOL d2d_dash_emit(struct d2d_dash_context *ctx, BOOL start_is_figure_end,
        BOOL end_is_figure_end, BOOL loop)
{
    const struct d2d_dash_piece *piece, *prev;
    D2D1_POINT_2F q_prev, q_next;
    size_t i, count = ctx->piece_count;
    BOOL ret = TRUE;

    ctx->piece_count = 0;
    for (i = 0; i < count && ret; ++i)
    {
        enum d2d_outline_end start = D2D_OUTLINE_END_JOIN, end = D2D_OUTLINE_END_JOIN;

        piece = &ctx->pieces[i];
        if (!loop && !i)
            start = start_is_figure_end ? D2D_OUTLINE_END_START_CAP : D2D_OUTLINE_END_DASH_CAP;
        if (!loop && i == count - 1)
            end = end_is_figure_end ? D2D_OUTLINE_END_END_CAP : D2D_OUTLINE_END_DASH_CAP;
        if (piece->quad)
            ret = d2d_geometry_outline_add_bezier_segment(ctx->outline, &piece->p0, &piece->c, &piece->p1,
                    start, end);
        else
            ret = d2d_geometry_outline_add_line_segment(ctx->outline, &piece->p0, &piece->p1, start, end);

        if (ret && (i || loop))
        {
            prev = &ctx->pieces[i ? i - 1 : count - 1];
            d2d_dash_piece_in_dir(prev, &q_prev);
            d2d_point_scale(&q_prev, -1.0f);
            d2d_dash_piece_out_dir(piece, &q_next);
            ret = d2d_geometry_outline_add_join(ctx->outline, &q_prev, &piece->p0, &q_next);
        }
    }
    if (!ret || loop || !count)
        return ret;

    d2d_dash_piece_out_dir(&ctx->pieces[0], &q_next);
    d2d_point_scale(&q_next, -1.0f);
    d2d_dash_piece_in_dir(&ctx->pieces[count - 1], &q_prev);
    return d2d_geometry_outline_add_cap(ctx->outline, &ctx->pieces[0].p0, &q_next, TRUE, !start_is_figure_end)
            && d2d_geometry_outline_add_cap(ctx->outline, &ctx->pieces[count - 1].p1, &q_prev, FALSE,
            !end_is_figure_end);
}

static BOOL d2d_dash_emit_interval(struct d2d_dash_context *ctx, float a, float b, BOOL closed)
{
    BOOL start_is_figure_end = !closed && a <= 0.0f, end_is_figure_end = !closed && b >= ctx->length;

    if (b > a)
    {
        if (!d2d_dash_collect(ctx, a, b))
            return FALSE;
        if (ctx->piece_count)
            return d2d_dash_emit(ctx, start_is_figure_end, end_is_figure_end, FALSE);
    }
    return d2d_dash_emit_dot_at(ctx, a, start_is_figure_end, end_is_figure_end);
}

/* Lay the pattern along the segments of one figure. The pattern restarts with
 * every figure, at the position dashOffset. */
static BOOL d2d_dash_figure(struct d2d_dash_context *ctx, BOOL closed, const D2D1_POINT_2F *first_vertex)
{
    const struct d2d_dash_pattern *pattern = ctx->pattern;
    const struct d2d_dash_interval *first;
    float s, end, p, length = ctx->length;
    unsigned int idx = 0;
    size_t i;

    ctx->interval_count = 0;
    p = pattern->offset;
    while (p > pattern->dashes[idx] || (p == pattern->dashes[idx] && pattern->dashes[idx] != 0.0f))
    {
        p -= pattern->dashes[idx];
        idx = (idx + 1) % pattern->count;
    }

    if (!(length > 0.0f))
    {
        /* A figure of length zero, e.g. DrawLine() from a point to itself:
         * Windows draws the caps if the pattern is on there. */
        D2D1_POINT_2F tangent = {1.0f, 0.0f};

        if (idx & 1)
            return TRUE;
        return d2d_dash_emit_dot(ctx, first_vertex, &tangent, !closed, !closed);
    }

    s = 0.0f;
    end = pattern->dashes[idx] - p;
    for (;;)
    {
        if (!(idx & 1))
        {
            if (ctx->interval_count == D2D_DASH_MAX_INTERVALS)
            {
                FIXME("More than %u dashes in a figure, drawing the rest of the figure solid.\n",
                        D2D_DASH_MAX_INTERVALS);
                ctx->intervals[ctx->interval_count - 1].b = length;
                break;
            }
            if (!d2d_array_reserve((void **)&ctx->intervals, &ctx->intervals_size,
                    ctx->interval_count + 1, sizeof(*ctx->intervals)))
                return FALSE;
            ctx->intervals[ctx->interval_count].a = s;
            ctx->intervals[ctx->interval_count].b = min(end, length);
            ++ctx->interval_count;
        }
        if (end > length)
            break;
        s = end;
        idx = (idx + 1) % pattern->count;
        end = s + pattern->dashes[idx];
    }

    if (!ctx->interval_count)
        return TRUE;

    /* A dash all around a closed figure is drawn like a solid one, with the
     * join at the start point. Otherwise the start point of a closed figure
     * ends the dashes there with dash caps, even where one dash ends exactly
     * where the next begins. */
    first = &ctx->intervals[0];
    if (closed && ctx->interval_count == 1 && first->a <= 0.0f && first->b >= length)
    {
        if (!d2d_dash_collect(ctx, 0.0f, length))
            return FALSE;
        return d2d_dash_emit(ctx, FALSE, FALSE, TRUE);
    }

    for (i = 0; i < ctx->interval_count; ++i)
    {
        if (!d2d_dash_emit_interval(ctx, ctx->intervals[i].a, ctx->intervals[i].b, closed))
            return FALSE;
    }

    return TRUE;
}

/* The segments of a figure as Simplify() reports them. The fill code inserts
 * vertices into the figures when the path is closed (intersections, also with
 * the implied closing edge of an open figure, and curve splits); like
 * d2d_figure_simplify() this skips them and takes each cubic from its original
 * control points, split into quadratics the way AddBezier() does. */
static BOOL d2d_dash_add_figure(struct d2d_dash_context *ctx, const struct d2d_figure *figure)
{
    struct d2d_quadratic_bezier quadratics[D2D_BEZIER_MAX_QUADRATICS];
    BOOL closed = !!(figure->flags & D2D_FIGURE_FLAG_CLOSED);
    enum d2d_vertex_type type = D2D_VERTEX_TYPE_NONE;
    unsigned int j, quadratic_count;
    D2D1_POINT_2F cubic[4], p, first;
    size_t i, bezier_idx;

    ctx->segment_count = 0;
    ctx->length = 0.0f;

    for (i = 0; i < figure->vertex_count; ++i)
    {
        if (figure->vertex_types[i] == D2D_VERTEX_TYPE_NONE)
            continue;
        p = figure->vertices[i];
        type = figure->vertex_types[i];
        break;
    }
    if (i == figure->vertex_count)
    {
        if (!figure->vertex_count)
            return TRUE;
        p = figure->vertices[0];
    }
    first = p;

    for (bezier_idx = 0, ++i; i < figure->vertex_count; ++i)
    {
        enum d2d_vertex_type next_type;

        if ((next_type = figure->vertex_types[i]) == D2D_VERTEX_TYPE_NONE
                || d2d_vertex_type_is_split_bezier(next_type))
            continue;

        if (type == D2D_VERTEX_TYPE_BEZIER)
        {
            cubic[0] = p;
            cubic[1] = figure->original_bezier_controls[bezier_idx++];
            cubic[2] = figure->original_bezier_controls[bezier_idx++];
            cubic[3] = figure->vertices[i];
            quadratic_count = d2d_cubic_bezier_to_quadratics(cubic, quadratics);
            for (j = 0; j < quadratic_count; ++j)
            {
                if (!d2d_dash_add_segment(ctx, &quadratics[j].p0, &quadratics[j].control, &quadratics[j].p2))
                    return FALSE;
            }
        }
        else if (!d2d_dash_add_segment(ctx, &p, NULL, &figure->vertices[i]))
        {
            return FALSE;
        }
        p = figure->vertices[i];
        type = next_type;
    }

    if (closed && memcmp(&p, &first, sizeof(p)) && !d2d_dash_add_segment(ctx, &p, NULL, &first))
        return FALSE;

    return d2d_dash_figure(ctx, closed, &first);
}

void d2d_geometry_destroy_dashed_outline(struct d2d_geometry *outline)
{
    if (!outline)
        return;
    free(outline->outline.arc_faces);
    free(outline->outline.arcs);
    free(outline->outline.bezier_faces);
    free(outline->outline.beziers);
    free(outline->outline.faces);
    free(outline->outline.vertices);
    free(outline);
}

/* Build the outline of the dashed stroke of a geometry, or return NULL if the
 * stroke style has no usable dash pattern. unit is the width the pattern is a
 * multiple of, metric the linear map the arc lengths are measured through. */
struct d2d_geometry *d2d_geometry_create_dashed_outline(ID2D1Geometry *iface,
        ID2D1StrokeStyle *stroke_style, float unit, const D2D1_MATRIX_3X2_F *metric)
{
    struct d2d_geometry *geometry = unsafe_impl_from_ID2D1Geometry(iface), *path;
    struct d2d_dash_context ctx = {0};
    struct d2d_dash_pattern pattern;
    ID2D1PathGeometry *tmp = NULL;
    ID2D1GeometrySink *sink;
    BOOL ret = FALSE;
    HRESULT hr;
    size_t i;

    if (!d2d_dash_pattern_init(&pattern, stroke_style, unit))
        return NULL;

    if (iface->lpVtbl == (const ID2D1GeometryVtbl *)&d2d_path_geometry_vtbl)
    {
        path = geometry;
    }
    else
    {
        /* The other geometries have no figures of their own; Simplify() hands
         * them over with the transform of a transformed geometry applied, which
         * is where its stroke is laid out. */
        if (FAILED(hr = ID2D1Factory_CreatePathGeometry(geometry->factory, &tmp)))
            return NULL;
        if (FAILED(hr = ID2D1PathGeometry_Open(tmp, &sink)))
        {
            ID2D1PathGeometry_Release(tmp);
            return NULL;
        }
        hr = ID2D1Geometry_Simplify(iface, D2D1_GEOMETRY_SIMPLIFICATION_OPTION_CUBICS_AND_LINES, NULL,
                D2D1_DEFAULT_FLATTENING_TOLERANCE, (ID2D1SimplifiedGeometrySink *)sink);
        if (SUCCEEDED(hr))
            hr = ID2D1GeometrySink_Close(sink);
        ID2D1GeometrySink_Release(sink);
        if (FAILED(hr))
        {
            WARN("Failed to simplify geometry %p, hr %#lx.\n", iface, hr);
            ID2D1PathGeometry_Release(tmp);
            return NULL;
        }
        path = unsafe_impl_from_ID2D1Geometry((ID2D1Geometry *)tmp);
    }

    if (!(ctx.outline = calloc(1, sizeof(*ctx.outline))))
        goto done;
    ctx.outline->transform = path->transform;
    ctx.metric = *metric;
    ctx.pattern = &pattern;

    for (i = 0; i < path->u.path.figure_count; ++i)
    {
        if (!d2d_dash_add_figure(&ctx, &path->u.path.figures[i]))
        {
            ERR("Failed to build the dashed outline.\n");
            goto done;
        }
    }
    ret = TRUE;

done:
    free(ctx.intervals);
    free(ctx.pieces);
    free(ctx.segments);
    if (tmp)
        ID2D1PathGeometry_Release(tmp);
    if (!ret)
    {
        d2d_geometry_destroy_dashed_outline(ctx.outline);
        return NULL;
    }
    return ctx.outline;
}

struct d2d_geometry *unsafe_impl_from_ID2D1Geometry(ID2D1Geometry *iface)
{
    if (!iface)
        return NULL;
    assert(iface->lpVtbl == (const ID2D1GeometryVtbl *)&d2d_ellipse_geometry_vtbl
            || iface->lpVtbl == (const ID2D1GeometryVtbl *)&d2d_path_geometry_vtbl
            || iface->lpVtbl == (const ID2D1GeometryVtbl *)&d2d_rectangle_geometry_vtbl
            || iface->lpVtbl == (const ID2D1GeometryVtbl *)&d2d_rounded_rectangle_geometry_vtbl
            || iface->lpVtbl == (const ID2D1GeometryVtbl *)&d2d_transformed_geometry_vtbl
            || iface->lpVtbl == (const ID2D1GeometryVtbl *)&d2d_geometry_group_vtbl);
    return CONTAINING_RECORD(iface, struct d2d_geometry, ID2D1Geometry_iface);
}

static inline struct d2d_geometry_realization *impl_from_ID2D1GeometryRealization(
        ID2D1GeometryRealization *iface)
{
    return CONTAINING_RECORD(iface, struct d2d_geometry_realization, ID2D1GeometryRealization_iface);
}

static HRESULT STDMETHODCALLTYPE d2d_geometry_realization_QueryInterface(
        ID2D1GeometryRealization *iface, REFIID iid, void **out)
{
    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (IsEqualGUID(iid, &IID_ID2D1GeometryRealization)
            || IsEqualGUID(iid, &IID_ID2D1Resource)
            || IsEqualGUID(iid, &IID_IUnknown))
    {
        ID2D1GeometryRealization_AddRef(iface);
        *out = iface;
        return S_OK;
    }

    WARN("%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid(iid));

    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE d2d_geometry_realization_AddRef(ID2D1GeometryRealization *iface)
{
    struct d2d_geometry_realization *realization = impl_from_ID2D1GeometryRealization(iface);
    ULONG refcount = InterlockedIncrement(&realization->refcount);

    TRACE("%p increasing refcount to %lu.\n", iface, refcount);

    return refcount;
}

static ULONG STDMETHODCALLTYPE d2d_geometry_realization_Release(ID2D1GeometryRealization *iface)
{
    struct d2d_geometry_realization *realization = impl_from_ID2D1GeometryRealization(iface);
    ULONG refcount = InterlockedDecrement(&realization->refcount);

    TRACE("%p decreasing refcount to %lu.\n", iface, refcount);

    if (!refcount)
    {
        if (realization->stroke_style)
            ID2D1StrokeStyle_Release(realization->stroke_style);
        if (realization->mesh_cache)
            d2d_fill_aa_mesh_cache_destroy(realization->mesh_cache);
        ID2D1Geometry_Release(realization->geometry);
        ID2D1Factory_Release(realization->factory);
        free(realization);
    }

    return refcount;
}

static void STDMETHODCALLTYPE d2d_geometry_realization_GetFactory(ID2D1GeometryRealization *iface,
        ID2D1Factory **factory)
{
    struct d2d_geometry_realization *realization = impl_from_ID2D1GeometryRealization(iface);

    TRACE("iface %p, factory %p.\n", iface, factory);

    ID2D1Factory_AddRef(*factory = realization->factory);
}

static const ID2D1GeometryRealizationVtbl d2d_geometry_realization_vtbl =
{
    d2d_geometry_realization_QueryInterface,
    d2d_geometry_realization_AddRef,
    d2d_geometry_realization_Release,
    d2d_geometry_realization_GetFactory,
};

HRESULT d2d_geometry_realization_init(struct d2d_geometry_realization *realization,
        ID2D1Factory *factory, ID2D1Geometry *geometry)
{
    realization->ID2D1GeometryRealization_iface.lpVtbl = &d2d_geometry_realization_vtbl;
    realization->refcount = 1;
    ID2D1Factory_AddRef(realization->factory = factory);
    ID2D1Geometry_AddRef(realization->geometry = geometry);

    return S_OK;
}

struct d2d_geometry_realization *unsafe_impl_from_ID2D1GeometryRealization(ID2D1GeometryRealization *iface)
{
    if (!iface)
        return NULL;
    assert(iface->lpVtbl == &d2d_geometry_realization_vtbl);
    return CONTAINING_RECORD(iface, struct d2d_geometry_realization, ID2D1GeometryRealization_iface);
}
