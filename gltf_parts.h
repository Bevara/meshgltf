/*
 *  What a glTF reader and the filters that decompress its geometry say to each
 *  other. The reader sends the model with its compressed parts laid out; the
 *  other filter sends the model back with the same parts decompressed. Numbers
 *  are 32 bits, little endian, and everything starts on a multiple of 4.
 *
 *    "GLTP", number of parts, size of the model, 0, the model, the parts
 *
 *  A part to decompress:
 *    meshopt  view, count, stride, mode, filter, size of the data, the data
 *    Draco    accessor of the indices (GLTF_NONE without) and its type, number of
 *             attributes, size of the data, for each attribute its Draco id, its
 *             accessor, its type and its number of components, the data
 *  A part decompressed:
 *    GLTF_VIEW or GLTF_ACCESSOR, its index, stride, size of the data, the data
 *
 *  Types are those of glTF (5120 to 5126), modes and filters those of
 *  EXT_meshopt_compression in the order of its specification, from 0.
 */

#ifndef _GLTF_PARTS_H_
#define _GLTF_PARTS_H_

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define GLTF_PARTS_EXT "gltf-parts"
#define GLTF_DRACO_EXT "gltf-draco"
#define GLTF_MESHOPT_EXT "gltf-meshopt"

#define GLTF_NONE 0xffffffffu
enum { GLTF_VIEW = 1, GLTF_ACCESSOR };

typedef struct
{
	unsigned char *data;
	size_t size, room;
	int failed;
} GltfOut;

static inline unsigned char *gltf_room(GltfOut *o, size_t n)
{
	size_t need = (n + 3) & ~(size_t)3;
	if (o->failed || need < n || o->size + need < need || o->size + need > 0x7fffffff)
	{
		o->failed = 1;
		return NULL;
	}
	if (o->size + need > o->room)
	{
		size_t room = o->size + need + (o->room >> 1);
		unsigned char *p = (unsigned char *)realloc(o->data, room);
		if (!p)
		{
			o->failed = 1;
			return NULL;
		}
		o->data = p;
		o->room = room;
	}
	memset(o->data + o->size + (need ? need - 4 : 0), 0, need ? 4 : 0);
	o->size += need;
	return o->data + o->size - need;
}

static inline void gltf_put32(GltfOut *o, uint32_t v)
{
	unsigned char *p = gltf_room(o, 4);
	if (p)
		memcpy(p, &v, 4);
}

static inline void gltf_put(GltfOut *o, const void *data, size_t n)
{
	unsigned char *p = n ? gltf_room(o, n) : NULL;
	if (p)
		memcpy(p, data, n);
}

static inline void gltf_put_head(GltfOut *o, uint32_t parts, const void *model, size_t size)
{
	gltf_put(o, "GLTP", 4);
	gltf_put32(o, parts);
	gltf_put32(o, (uint32_t)size);
	gltf_put32(o, 0);
	gltf_put(o, model, size);
}

typedef struct
{
	const unsigned char *data;
	size_t size, at;
	int failed;
} GltfIn;

static inline const unsigned char *gltf_get(GltfIn *in, size_t n)
{
	size_t need = (n + 3) & ~(size_t)3;
	if (in->failed || need < n || need > in->size - in->at)
	{
		in->failed = 1;
		return NULL;
	}
	in->at += need;
	return in->data + in->at - need;
}

static inline uint32_t gltf_get32(GltfIn *in)
{
	uint32_t v = 0;
	const unsigned char *p = gltf_get(in, 4);
	if (p)
		memcpy(&v, p, 4);
	return v;
}

/* 1 when the data starts with the model and its parts. */
static inline int gltf_get_head(GltfIn *in, const void *data, size_t size, uint32_t *parts, const unsigned char **model, size_t *model_size)
{
	in->data = (const unsigned char *)data;
	in->size = size;
	in->at = 0;
	in->failed = 0;
	if (size < 16 || memcmp(data, "GLTP", 4) != 0)
		return 0;
	in->at = 4;
	*parts = gltf_get32(in);
	*model_size = gltf_get32(in);
	gltf_get32(in);
	*model = gltf_get(in, *model_size);
	return !in->failed;
}

#endif
