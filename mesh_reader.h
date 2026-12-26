/*
 *  What this filter reads - called by dmx_gltf.c.
 */

#ifndef _MESH_READER_H_
#define _MESH_READER_H_

#include "mesh.h"

/* m has been through mesh_init(), and is to be freed whatever the result. */
int mesh_read(Mesh *m, const unsigned char *data, size_t size);

/* Decodes a JPEG or PNG picture into a new texture; *index is -1, without an
 * error, when the picture is of another kind or damaged. */
int mesh_add_picture(Mesh *m, const unsigned char *data, size_t size, int *index);
/* Raw deflate; returns the number of bytes written, or -1. */
long mesh_inflate(unsigned char *out, size_t out_size, const unsigned char *in, size_t in_size);

#endif
