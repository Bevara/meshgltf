/*
 *  glTF 2.0, binary (GLB) or text with its data inside - see mesh_reader.h. The
 *  parsing is cgltf's; the scene is flattened into one Mesh, at rest: the
 *  default weights of the morph targets and the joints where the file puts
 *  them, no animation.
 */

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "mesh_reader.h"
#include "gltf_parts.h"

/* atoll is in no solver; the text is terminated */
static long long to_integer(const char *s)
{
	long long v = 0;
	int neg = *s == '-';
	for (s += neg; *s >= '0' && *s <= '9' && v < 900000000000000000LL; s++)
		v = v * 10 + (*s - '0');
	return neg ? -v : v;
}

#define CGLTF_ATOLL(s) to_integer(s)
#define CGLTF_IMPLEMENTATION
#include "cgltf/cgltf.h"

/* elements of one accessor: beyond, the file is refused rather than the page
 * brought down */
#define MAX_COUNT 50000000

static uint32_t gl_type(cgltf_component_type t)
{
	switch (t)
	{
	case cgltf_component_type_r_8: return 5120;
	case cgltf_component_type_r_8u: return 5121;
	case cgltf_component_type_r_16: return 5122;
	case cgltf_component_type_r_16u: return 5123;
	case cgltf_component_type_r_32u: return 5125;
	default: return 5126;
	}
}

static const cgltf_accessor *find(const cgltf_attribute *a, cgltf_size n, cgltf_attribute_type type, int index)
{
	cgltf_size i;
	for (i = 0; i < n; i++)
		if (a[i].type == type && a[i].index == index)
			return a[i].data;
	return NULL;
}

/* The accessor as floats, count x comps, in memory of its own. */
static int unpack(const cgltf_accessor *a, cgltf_size count, cgltf_size comps, float **out)
{
	*out = NULL;
	if (!a)
		return MESH_OK;
	if (a->count != count || cgltf_num_components(a->type) != comps)
		return MESH_ERR_BITSTREAM;
	*out = malloc((count ? count : 1) * comps * sizeof(float));
	if (!*out)
		return MESH_ERR_MEMORY;
	return cgltf_accessor_unpack_floats(a, *out, count * comps) == count * comps ? MESH_OK : MESH_ERR_BITSTREAM;
}

static void mul(float *r, const float *a, const float *b)
{
	float t[16];
	int i, j, k;
	for (i = 0; i < 4; i++)
		for (j = 0; j < 4; j++)
		{
			t[i * 4 + j] = 0;
			for (k = 0; k < 4; k++)
				t[i * 4 + j] += a[k * 4 + j] * b[i * 4 + k];
		}
	memcpy(r, t, sizeof(t));
}

static double det3(const float *m)
{
	return (double)m[0] * (m[5] * (double)m[10] - m[6] * (double)m[9])
	     - (double)m[4] * (m[1] * (double)m[10] - m[2] * (double)m[9])
	     + (double)m[8] * (m[1] * (double)m[6] - m[2] * (double)m[5]);
}

static void transform(MeshVertex *v, const float *m)
{
	float p[3], n[3];
	double c[9], l;
	int j;
	memcpy(p, v->p, sizeof(p));
	memcpy(n, v->n, sizeof(n));
	for (j = 0; j < 3; j++)
		v->p[j] = m[j] * p[0] + m[4 + j] * p[1] + m[8 + j] * p[2] + m[12 + j];
	/* normals go through the cofactors: the inverse transpose, but for a
	 * factor whose sign alone matters */
	c[0] = (double)m[5] * m[10] - (double)m[6] * m[9];
	c[1] = (double)m[6] * m[8] - (double)m[4] * m[10];
	c[2] = (double)m[4] * m[9] - (double)m[5] * m[8];
	c[3] = (double)m[2] * m[9] - (double)m[1] * m[10];
	c[4] = (double)m[0] * m[10] - (double)m[2] * m[8];
	c[5] = (double)m[1] * m[8] - (double)m[0] * m[9];
	c[6] = (double)m[1] * m[6] - (double)m[2] * m[5];
	c[7] = (double)m[2] * m[4] - (double)m[0] * m[6];
	c[8] = (double)m[0] * m[5] - (double)m[1] * m[4];
	{
		double q[3];
		for (j = 0; j < 3; j++)
			q[j] = c[j] * n[0] + c[3 + j] * n[1] + c[6 + j] * n[2];
		l = sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2]);
		if (det3(m) < 0)
			l = -l;
		for (j = 0; j < 3; j++)
			v->n[j] = l != 0 ? (float)(q[j] / l) : 0;
	}
}

static MeshWrap wrap_mode(cgltf_wrap_mode w)
{
	return w == cgltf_wrap_mode_clamp_to_edge ? MESH_CLAMP : w == cgltf_wrap_mode_mirrored_repeat ? MESH_MIRROR : MESH_REPEAT;
}

/* pictures[i]: -2 not decoded yet, -1 not usable, or the texture */
static int picture(Mesh *m, cgltf_data *data, const cgltf_image *image, int *pictures, int *tex)
{
	cgltf_size i = (cgltf_size)(image - data->images);
	int err = MESH_OK;
	if (pictures[i] == -2)
	{
		pictures[i] = -1;
		if (image->buffer_view && cgltf_buffer_view_data(image->buffer_view))
			err = mesh_add_picture(m, cgltf_buffer_view_data(image->buffer_view), image->buffer_view->size, &pictures[i]);
		else if (image->uri && strncmp(image->uri, "data:", 5) == 0)
		{
			const char *b = strstr(image->uri, ";base64,");
			if (b)
			{
				cgltf_options options;
				void *bytes = NULL;
				size_t n = strlen(b += 8), size;
				memset(&options, 0, sizeof(options));
				while (n && b[n - 1] == '=')
					n--;
				size = n / 4 * 3 + (n % 4 ? n % 4 - 1 : 0);
				if (size && cgltf_load_buffer_base64(&options, size, b, &bytes) == cgltf_result_success)
				{
					err = mesh_add_picture(m, bytes, size, &pictures[i]);
					free(bytes);
				}
			}
		}
	}
	*tex = pictures[i];
	return err;
}

static int add_material(Mesh *m, cgltf_data *data, const cgltf_material *g, int *pictures, int *texcoord, unsigned int *index)
{
	MeshMaterial mat;
	const cgltf_texture_view *view = NULL;
	int err;
	*texcoord = 0;
	*index = 0;
	if (!g)
		return MESH_OK;
	mesh_material_default(&mat);
	if (g->has_pbr_metallic_roughness)
	{
		memcpy(mat.color, g->pbr_metallic_roughness.base_color_factor, sizeof(mat.color));
		view = &g->pbr_metallic_roughness.base_color_texture;
	}
	else if (g->has_pbr_specular_glossiness)
	{
		memcpy(mat.color, g->pbr_specular_glossiness.diffuse_factor, sizeof(mat.color));
		view = &g->pbr_specular_glossiness.diffuse_texture;
	}
	if (view && view->texture && view->texture->image)
	{
		const cgltf_sampler *s = view->texture->sampler;
		err = picture(m, data, view->texture->image, pictures, &mat.tex);
		if (err != MESH_OK)
			return err;
		if (s)
		{
			mat.wrap[0] = wrap_mode(s->wrap_s);
			mat.wrap[1] = wrap_mode(s->wrap_t);
		}
		*texcoord = view->texcoord;
		if (view->has_transform)
		{
			const cgltf_texture_transform *t = &view->transform;
			float c = (float)cos(t->rotation), n = (float)sin(t->rotation);
			mat.uv[0] = c * t->scale[0];
			mat.uv[1] = n * t->scale[1];
			mat.uv[2] = t->offset[0];
			mat.uv[3] = -n * t->scale[0];
			mat.uv[4] = c * t->scale[1];
			mat.uv[5] = t->offset[1];
			if (t->has_texcoord)
				*texcoord = t->texcoord;
		}
	}
	mat.alpha = g->alpha_mode == cgltf_alpha_mode_mask ? MESH_MASK : g->alpha_mode == cgltf_alpha_mode_blend ? MESH_BLEND : MESH_OPAQUE;
	mat.cutoff = g->alpha_cutoff;
	mat.cull = !g->double_sided;
	mat.unlit = g->unlit;
	err = mesh_grow((void **)&m->mat, &m->cmat, m->nmat, 1, sizeof(MeshMaterial));
	if (err != MESH_OK)
		return err;
	m->mat[m->nmat] = mat;
	*index = (unsigned int)m->nmat++;
	return MESH_OK;
}

/* The joints' matrices, 16 floats each. */
static int skin_matrices(const cgltf_skin *skin, float **out)
{
	cgltf_size i;
	int err;
	*out = NULL;
	err = unpack(skin->inverse_bind_matrices, skin->joints_count, 16, out);
	if (err != MESH_OK)
		return err;
	if (!*out)
	{
		*out = calloc(skin->joints_count ? skin->joints_count : 1, 16 * sizeof(float));
		if (!*out)
			return MESH_ERR_MEMORY;
		for (i = 0; i < skin->joints_count; i++)
			(*out)[i * 16] = (*out)[i * 16 + 5] = (*out)[i * 16 + 10] = (*out)[i * 16 + 15] = 1;
	}
	for (i = 0; i < skin->joints_count; i++)
	{
		float world[16];
		cgltf_node_transform_world(skin->joints[i], world);
		mul(*out + i * 16, world, *out + i * 16);
	}
	return MESH_OK;
}

static int add_primitive(Mesh *m, cgltf_data *data, const cgltf_node *node, const cgltf_primitive *prim,
                         const float *world, const float *joints, int *pictures)
{
	const cgltf_accessor *pos = find(prim->attributes, prim->attributes_count, cgltf_attribute_type_position, 0), *a;
	float *p = NULL, *n = NULL, *t = NULL, *c = NULL, *w = NULL, *d = NULL;
	MeshVertex *v;
	cgltf_size count, i, k, comps = 0, corners;
	size_t base = m->nv;
	unsigned int mat = 0;
	int err, texcoord = 0, flip = !joints && det3(world) < 0;

	/* accessors without data are full of zeros: here they were not decompressed */
	if (prim->has_draco_mesh_compression && (!pos || !pos->buffer_view))
		return MESH_ERR_VARIANT;
	if (!pos || (prim->type >= cgltf_primitive_type_lines && prim->type <= cgltf_primitive_type_line_strip))
		return MESH_OK;
	count = pos->count;
	if (count > MAX_COUNT)
		return MESH_ERR_MEMORY;
	err = add_material(m, data, prim->material, pictures, &texcoord, &mat);
	if (err == MESH_OK)
		err = unpack(pos, count, 3, &p);
	if (err == MESH_OK)
		err = unpack(find(prim->attributes, prim->attributes_count, cgltf_attribute_type_normal, 0), count, 3, &n);
	if (err == MESH_OK && m->mat[mat].tex >= 0)
	{
		a = find(prim->attributes, prim->attributes_count, cgltf_attribute_type_texcoord, texcoord);
		err = unpack(a, count, 2, &t);
		if (!a)
			m->mat[mat].tex = -1;
	}
	a = find(prim->attributes, prim->attributes_count, cgltf_attribute_type_color, 0);
	if (err == MESH_OK && a)
	{
		comps = cgltf_num_components(a->type);
		err = comps == 3 || comps == 4 ? unpack(a, count, comps, &c) : MESH_ERR_BITSTREAM;
	}
	for (k = 0; k < prim->targets_count && err == MESH_OK; k++)
	{
		float weight = k < node->weights_count ? node->weights[k] : !node->weights_count && k < node->mesh->weights_count ? node->mesh->weights[k] : 0;
		if (weight == 0)
			continue;
		err = unpack(find(prim->targets[k].attributes, prim->targets[k].attributes_count, cgltf_attribute_type_position, 0), count, 3, &d);
		for (i = 0; d && err == MESH_OK && i < count * 3; i++)
			p[i] += weight * d[i];
		free(d);
		d = NULL;
		if (err == MESH_OK && n)
			err = unpack(find(prim->targets[k].attributes, prim->targets[k].attributes_count, cgltf_attribute_type_normal, 0), count, 3, &d);
		for (i = 0; d && err == MESH_OK && i < count * 3; i++)
			n[i] += weight * d[i];
		free(d);
		d = NULL;
	}
	if (err == MESH_OK)
		err = mesh_add_vertices(m, count, &v);
	if (err != MESH_OK)
		goto done;
	if (c || prim->material)
		m->colored = 1;
	for (i = 0; i < count; i++)
	{
		memcpy(v[i].p, p + i * 3, 3 * sizeof(float));
		if (n)
			memcpy(v[i].n, n + i * 3, 3 * sizeof(float));
		if (t)
			memcpy(v[i].t, t + i * 2, 2 * sizeof(float));
		if (c)
		{
			for (k = 0; k < 3; k++)
				v[i].c[k] = mesh_linear_to_srgb8(c[i * comps + k]);
			if (comps == 4)
			{
				float q = c[i * 4 + 3];
				v[i].c[3] = (unsigned char)(!(q > 0) ? 0 : q >= 1 ? 255 : q * 255 + 0.5f);
			}
		}
	}
	if (joints)
	{
		const cgltf_accessor *aj = find(prim->attributes, prim->attributes_count, cgltf_attribute_type_joints, 0);
		err = unpack(find(prim->attributes, prim->attributes_count, cgltf_attribute_type_weights, 0), count, 4, &w);
		if (err != MESH_OK)
			goto done;
		if (!aj || !w || aj->count != count)
			joints = NULL;
		for (i = 0; joints && i < count; i++)
		{
			float s[16] = {0}, sum = 0;
			cgltf_uint j[4] = {0, 0, 0, 0};
			int q;
			cgltf_accessor_read_uint(aj, i, j, 4);
			for (k = 0; k < 4; k++)
			{
				if (!(w[i * 4 + k] > 0) || j[k] >= node->skin->joints_count)
					continue;
				sum += w[i * 4 + k];
				for (q = 0; q < 16; q++)
					s[q] += w[i * 4 + k] * joints[(size_t)j[k] * 16 + q];
			}
			if (sum > 0)
				for (q = 0; q < 16; q++)
					s[q] /= sum;
			transform(&v[i], sum > 0 ? s : world);
		}
	}
	if (!joints)
		for (i = 0; i < count; i++)
			transform(&v[i], world);

	if (prim->type == cgltf_primitive_type_points)
		goto done;
	corners = prim->indices ? prim->indices->count : count;
	if (corners > MAX_COUNT * (cgltf_size)4)
	{
		err = MESH_ERR_MEMORY;
		goto done;
	}
	for (i = prim->type == cgltf_primitive_type_triangles ? 0 : 2; err == MESH_OK;)
	{
		cgltf_size x[3], s;
		if (prim->type == cgltf_primitive_type_triangles)
		{
			if (i + 3 > corners)
				break;
			x[0] = i;
			x[1] = i + 1;
			x[2] = i + 2;
			i += 3;
		}
		else
		{
			if (i >= corners)
				break;
			x[0] = prim->type == cgltf_primitive_type_triangle_fan ? 0 : i & 1 ? i - 1 : i - 2;
			x[1] = prim->type == cgltf_primitive_type_triangle_fan ? i - 1 : i & 1 ? i - 2 : i - 1;
			x[2] = i;
			i++;
		}
		for (k = 0; k < 3; k++)
			if (prim->indices)
				x[k] = cgltf_accessor_read_index(prim->indices, x[k]);
		if (x[0] >= count || x[1] >= count || x[2] >= count)
		{
			err = MESH_ERR_BITSTREAM;
			break;
		}
		if (flip)
		{
			s = x[1];
			x[1] = x[2];
			x[2] = s;
		}
		err = mesh_add_triangle(m, base + x[0], base + x[1], base + x[2], mat);
	}
done:
	free(p);
	free(n);
	free(t);
	free(c);
	free(w);
	free(d);
	return err;
}

static int in_scene(const cgltf_scene *scene, const cgltf_node *node)
{
	cgltf_size i;
	while (node->parent)
		node = node->parent;
	for (i = 0; i < scene->nodes_count; i++)
		if (scene->nodes[i] == node)
			return 1;
	return 0;
}

/* The parts of the file that another filter decompresses: those of one extension
 * at a time, nothing when there are none left. */
static int parts_to_ask(const cgltf_data *data, const unsigned char *bytes, size_t size, GltfOut *out, const char **ext)
{
	cgltf_size i, j, k;
	uint32_t n = 0;

	for (i = 0; i < data->buffer_views_count; i++)
		n += data->buffer_views[i].has_meshopt_compression && !cgltf_buffer_view_data(&data->buffer_views[i]);
	if (n)
	{
		*ext = GLTF_MESHOPT_EXT;
		gltf_put_head(out, n, bytes, size);
		for (i = 0; i < data->buffer_views_count; i++)
		{
			const cgltf_buffer_view *v = &data->buffer_views[i];
			const cgltf_meshopt_compression *c = &v->meshopt_compression;
			if (!v->has_meshopt_compression || cgltf_buffer_view_data(v))
				continue;
			if (!c->buffer->data || c->size > size)
				return MESH_ERR_BITSTREAM;
			gltf_put32(out, (uint32_t)i);
			gltf_put32(out, (uint32_t)c->count);
			gltf_put32(out, (uint32_t)c->stride);
			gltf_put32(out, (uint32_t)c->mode - 1);
			gltf_put32(out, (uint32_t)c->filter);
			gltf_put32(out, (uint32_t)c->size);
			gltf_put(out, (const unsigned char *)c->buffer->data + c->offset, c->size);
		}
		return out->failed ? MESH_ERR_MEMORY : MESH_OK;
	}

	for (i = 0; i < data->meshes_count; i++)
		for (j = 0; j < data->meshes[i].primitives_count; j++)
		{
			const cgltf_primitive *p = &data->meshes[i].primitives[j];
			const cgltf_accessor *pos = find(p->attributes, p->attributes_count, cgltf_attribute_type_position, 0);
			n += p->has_draco_mesh_compression && pos && !pos->buffer_view;
		}
	if (!n)
		return MESH_OK;
	*ext = GLTF_DRACO_EXT;
	gltf_put_head(out, n, bytes, size);
	for (i = 0; i < data->meshes_count; i++)
		for (j = 0; j < data->meshes[i].primitives_count; j++)
		{
			const cgltf_primitive *p = &data->meshes[i].primitives[j];
			const cgltf_draco_mesh_compression *c = &p->draco_mesh_compression;
			const cgltf_accessor *pos = find(p->attributes, p->attributes_count, cgltf_attribute_type_position, 0);
			const unsigned char *b;
			uint32_t known = 0;
			if (!p->has_draco_mesh_compression || !pos || pos->buffer_view)
				continue;
			b = cgltf_buffer_view_data(c->buffer_view);
			if (!b)
				return MESH_ERR_BITSTREAM;
			for (k = 0; k < c->attributes_count; k++)
				known += find(p->attributes, p->attributes_count, c->attributes[k].type, c->attributes[k].index) != NULL;
			gltf_put32(out, p->indices ? (uint32_t)(p->indices - data->accessors) : GLTF_NONE);
			gltf_put32(out, p->indices ? gl_type(p->indices->component_type) : 0);
			gltf_put32(out, known);
			gltf_put32(out, (uint32_t)c->buffer_view->size);
			for (k = 0; k < c->attributes_count; k++)
			{
				const cgltf_accessor *a = find(p->attributes, p->attributes_count, c->attributes[k].type, c->attributes[k].index);
				if (!a)
					continue;
				/* cgltf takes the ids of Draco for accessors */
				gltf_put32(out, (uint32_t)(c->attributes[k].data - data->accessors));
				gltf_put32(out, (uint32_t)(a - data->accessors));
				gltf_put32(out, gl_type(a->component_type));
				gltf_put32(out, (uint32_t)cgltf_num_components(a->type));
			}
			gltf_put(out, b, c->buffer_view->size);
		}
	return out->failed ? MESH_ERR_MEMORY : MESH_OK;
}

/* Puts the parts that came back decompressed where the file has none. */
static int attach(cgltf_data *data, GltfIn *in, uint32_t parts, cgltf_buffer_view *views)
{
	uint32_t i;
	for (i = 0; i < parts; i++)
	{
		uint32_t kind = gltf_get32(in), index = gltf_get32(in), stride = gltf_get32(in), size = gltf_get32(in);
		const unsigned char *b = gltf_get(in, size);
		if (!b)
			return MESH_ERR_BITSTREAM;
		if (kind == GLTF_VIEW)
		{
			cgltf_buffer_view *v = index < data->buffer_views_count ? &data->buffer_views[index] : NULL;
			if (!v || v->data || v->size > size)
				return MESH_ERR_BITSTREAM;
			v->data = malloc(size ? size : 1);
			if (!v->data)
				return MESH_ERR_MEMORY;
			memcpy(v->data, b, size);
		}
		else if (kind == GLTF_ACCESSOR)
		{
			cgltf_accessor *a = index < data->accessors_count ? &data->accessors[index] : NULL;
			if (!a || a->count > size || !stride || a->count * stride > size || cgltf_calc_size(a->type, a->component_type) > stride)
				return MESH_ERR_BITSTREAM;
			views[i].data = (void *)b;
			views[i].size = size;
			a->buffer_view = &views[i];
			a->offset = 0;
			a->stride = stride;
			a->is_sparse = 0;
		}
		else
			return MESH_ERR_BITSTREAM;
	}
	return MESH_OK;
}

int mesh_read(Mesh *m, const unsigned char *bytes, size_t size, GltfOut *ask, const char **ext)
{
	GltfIn in;
	uint32_t parts = 0;
	const unsigned char *model;
	size_t model_size;
	cgltf_buffer_view *views = NULL;
	cgltf_options options;
	cgltf_data *data = NULL;
	const cgltf_scene *scene;
	cgltf_size i, k;
	int *pictures = NULL, err = MESH_OK;

	if (gltf_get_head(&in, bytes, size, &parts, &model, &model_size))
	{
		if (parts > (in.size - in.at) / 16)
			return MESH_ERR_BITSTREAM;
		bytes = model;
		size = model_size;
	}
	memset(&options, 0, sizeof(options));
	switch (cgltf_parse(&options, bytes, size, &data))
	{
	case cgltf_result_success: break;
	case cgltf_result_out_of_memory: return MESH_ERR_MEMORY;
	case cgltf_result_legacy_gltf: return MESH_ERR_VARIANT;
	default: return MESH_ERR_BITSTREAM;
	}
	for (i = 0; i < data->buffers_count && err == MESH_OK; i++)
	{
		cgltf_buffer *b = &data->buffers[i];
		const char *q;
		if (!b->uri)
		{
			if (i == 0 && data->bin && data->bin_size >= b->size)
				b->data = (void *)data->bin;
			else
			{
				/* the buffer of the parts once decompressed has no data */
				for (k = 0; k < data->buffer_views_count; k++)
					if (data->buffer_views[k].buffer == b && !data->buffer_views[k].has_meshopt_compression)
						err = MESH_ERR_BITSTREAM;
			}
		}
		else if (strncmp(b->uri, "data:", 5) != 0)
			err = MESH_ERR_EXTERNAL;
		else if (!(q = strstr(b->uri, ";base64,")) || strlen(q + 8) / 4 * 3 + 3 < b->size
		         || cgltf_load_buffer_base64(&options, b->size, q + 8, &b->data) != cgltf_result_success)
			err = MESH_ERR_BITSTREAM;
		else
			b->data_free_method = cgltf_data_free_method_memory_free;
	}
	/* the bounds of every view and index, and nodes that would be their own
	 * ancestors */
	if (err == MESH_OK && cgltf_validate(data) != cgltf_result_success)
		err = MESH_ERR_BITSTREAM;
	if (err == MESH_OK && parts)
	{
		views = calloc(parts, sizeof(*views));
		err = views ? attach(data, &in, parts, views) : MESH_ERR_MEMORY;
	}
	if (err == MESH_OK)
		err = parts_to_ask(data, bytes, size, ask, ext);
	if (err == MESH_OK && *ext)
	{
		/* twice the same question would never end */
		cgltf_free(data);
		free(views);
		return parts ? MESH_ERR_VARIANT : MESH_OK;
	}
	if (err == MESH_OK)
	{
		pictures = malloc((data->images_count + 1) * sizeof(int));
		if (!pictures)
			err = MESH_ERR_MEMORY;
		for (i = 0; pictures && i < data->images_count; i++)
			pictures[i] = -2;
	}
	scene = data->scene ? data->scene : data->scenes_count ? data->scenes : NULL;
	for (i = 0; i < data->nodes_count && err == MESH_OK; i++)
	{
		const cgltf_node *node = &data->nodes[i];
		float world[16], *joints = NULL;
		if (!node->mesh || (scene && !in_scene(scene, node)))
			continue;
		cgltf_node_transform_world(node, world);
		if (node->skin)
			err = skin_matrices(node->skin, &joints);
		for (k = 0; k < node->mesh->primitives_count && err == MESH_OK; k++)
			err = add_primitive(m, data, node, &node->mesh->primitives[k], world, joints, pictures);
		free(joints);
	}
	free(pictures);
	cgltf_free(data);
	free(views);
	if (err == MESH_OK && !m->nv)
		err = MESH_ERR_EMPTY;
	return err;
}
