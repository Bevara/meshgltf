/*
 *			GPAC - Multimedia Framework C SDK
 *
 *  This file is part of GPAC / glTF 2.0 reader filter.
 *
 *  It reads the model and passes it on, in memory, to the filter that draws it
 *  (mesh3d). The reader (mesh_*.c) has no GPAC dependency, see mesh.h.
 */

#include <gpac/filters.h>
#include <gpac/constants.h>
#include <stdlib.h>
#include <string.h>

#include "mesh_reader.h"

typedef struct
{
	GF_FilterPid *ipid, *opid;
	Bool done;
	/* what is to be sent once the output is connected */
	Bool ready;
	Mesh mesh;
	GltfOut ask;
	const char *ext;
} GF_MeshDmxCtx;

/* The drawing filter for a model, the one that decompresses it otherwise. */
static GF_Err output_pid(GF_Filter *filter, GF_MeshDmxCtx *ctx, const char *ext)
{
	if (!ctx->opid)
		ctx->opid = gf_filter_pid_new(filter);
	if (!ctx->opid)
		return GF_OUT_OF_MEM;
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_STREAM_TYPE, &PROP_UINT(GF_STREAM_FILE));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_FILE_EXT, &PROP_STRING(ext ? ext : MESH_STREAM_EXT));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_MIME, ext ? NULL : &PROP_STRING(MESH_STREAM_MIME));
	return GF_OK;
}

static GF_Err gltfdmx_configure_pid(GF_Filter *filter, GF_FilterPid *pid, Bool is_remove)
{
	GF_MeshDmxCtx *ctx = (GF_MeshDmxCtx *)gf_filter_get_udta(filter);

	if (is_remove)
	{
		if (ctx->opid)
		{
			gf_filter_pid_remove(ctx->opid);
			ctx->opid = NULL;
		}
		ctx->ipid = NULL;
		return GF_OK;
	}
	if (!gf_filter_pid_check_caps(pid))
		return GF_NOT_SUPPORTED;

	ctx->ipid = pid;
	gf_filter_pid_set_framing_mode(pid, GF_TRUE);

	/* what comes out depends on the model: see output_pid() */
	return GF_OK;
}

static Bool gltfdmx_process_event(GF_Filter *filter, const GF_FilterEvent *evt)
{
	return GF_FALSE;
}

static void free_chunk(GF_Filter *filter, GF_FilterPid *pid, GF_FilterPacket *pck)
{
	u32 size;
	free((void *)gf_filter_pck_get_data(pck, &size));
}

/* The arrays of the model become the packets, without a copy. */
static GF_Err send_mesh(GF_MeshDmxCtx *ctx, Mesh *m)
{
	MeshPack pack;
	const void *data;
	size_t size;
	void **owner;
	u32 i;
	GF_Err e = mesh_pack(m, &pack) == MESH_OK ? GF_OK : GF_OUT_OF_MEM;
	for (i = 0; !e && mesh_pack_chunk(m, &pack, i, &data, &size, &owner); i++)
	{
		GF_FilterPacket *dst;
		if (!size)
			continue;
		if (owner)
			dst = gf_filter_pck_new_shared(ctx->opid, data, (u32)size, free_chunk);
		else
		{
			u8 *out;
			dst = gf_filter_pck_new_alloc(ctx->opid, (u32)size, &out);
			if (dst)
				memcpy(out, data, size);
		}
		if (!dst)
		{
			e = GF_OUT_OF_MEM;
			break;
		}
		if (owner)
			*owner = NULL;
		gf_filter_pck_set_framing(dst, GF_TRUE, GF_TRUE);
		gf_filter_pck_set_sap(dst, GF_FILTER_SAP_1);
		e = gf_filter_pck_send(dst);
	}
	free(pack.pictures);
	return e;
}

static GF_Err send_parts(GF_MeshDmxCtx *ctx)
{
	GltfOut *ask = &ctx->ask;
	GF_FilterPacket *dst = gf_filter_pck_new_shared(ctx->opid, ask->data, (u32)ask->size, free_chunk);
	if (!dst)
		return GF_OUT_OF_MEM;
	ask->data = NULL;
	gf_filter_pck_set_framing(dst, GF_TRUE, GF_TRUE);
	gf_filter_pck_set_sap(dst, GF_FILTER_SAP_1);
	return gf_filter_pck_send(dst);
}

static void release(GF_MeshDmxCtx *ctx)
{
	mesh_release(&ctx->mesh);
	memset(&ctx->mesh, 0, sizeof(ctx->mesh));
	free(ctx->ask.data);
	memset(&ctx->ask, 0, sizeof(ctx->ask));
}

static void gltfdmx_finalize(GF_Filter *filter)
{
	release((GF_MeshDmxCtx *)gf_filter_get_udta(filter));
}

static GF_Err gltfdmx_process(GF_Filter *filter)
{
	GF_FilterPacket *pck;
	const u8 *data;
	const char *why;
	u32 size;
	int res;
	GF_Err e;
	GF_MeshDmxCtx *ctx = (GF_MeshDmxCtx *)gf_filter_get_udta(filter);

	if (ctx->ready)
	{
		/* a session does not call a filter whose output is being connected */
		ctx->ready = GF_FALSE;
		e = ctx->ext ? send_parts(ctx) : send_mesh(ctx, &ctx->mesh);
		release(ctx);
		gf_filter_pid_set_eos(ctx->opid);
		return e ? e : GF_EOS;
	}
	if (ctx->done)
		return GF_EOS;
	pck = gf_filter_pid_get_packet(ctx->ipid);
	if (!pck)
	{
		if (gf_filter_pid_is_eos(ctx->ipid))
		{
			if (ctx->opid)
				gf_filter_pid_set_eos(ctx->opid);
			return GF_EOS;
		}
		return GF_OK;
	}
	data = gf_filter_pck_get_data(pck, &size);
	if (!data)
	{
		gf_filter_pid_drop_packet(ctx->ipid);
		return GF_IO_ERR;
	}

	ctx->done = GF_TRUE;
	res = mesh_init(&ctx->mesh);
	if (res == MESH_OK)
		res = mesh_read(&ctx->mesh, data, size, &ctx->ask, &ctx->ext);
	gf_filter_pid_drop_packet(ctx->ipid);
	if (res == MESH_OK)
	{
		e = output_pid(filter, ctx, ctx->ext);
		if (e)
			return e;
		ctx->ready = GF_TRUE;
		gf_filter_post_process_task(filter);
		return GF_OK;
	}
	release(ctx);
	why = res == MESH_ERR_MEMORY ? "Not enough memory" :
	      res == MESH_ERR_VARIANT ? "Unsupported variant of this format" :
	      res == MESH_ERR_EXTERNAL ? "The data of this model are in other files" :
	      res == MESH_ERR_EMPTY ? "Nothing to draw in this file" : "Truncated or malformed file";
	GF_LOG(GF_LOG_ERROR, GF_LOG_CONTAINER, ("[GltfDmx] %s\n", why));
	if (ctx->opid)
		gf_filter_pid_set_eos(ctx->opid);
	gf_filter_setup_failure(filter, GF_NOT_SUPPORTED);
	return res == MESH_ERR_MEMORY ? GF_OUT_OF_MEM :
	       res == MESH_ERR_VARIANT || res == MESH_ERR_EXTERNAL ? GF_NOT_SUPPORTED : GF_NON_COMPLIANT_BITSTREAM;
}

/* No MIME type here: a filter that has some is only given the files that come with
 * one of them, and web servers have types of their own for these. */
static const GF_FilterCapability GltfDmxCaps[] =
	{
		CAP_UINT(GF_CAPS_INPUT, GF_PROP_PID_STREAM_TYPE, GF_STREAM_FILE),
		CAP_STRING(GF_CAPS_INPUT, GF_PROP_PID_FILE_EXT, "glb|gltf|" GLTF_PARTS_EXT),
		CAP_UINT(GF_CAPS_OUTPUT, GF_PROP_PID_STREAM_TYPE, GF_STREAM_FILE),
};

GF_FilterRegister GltfDmxRegister = {
	.name = "gltfdmx",
	GF_FS_SET_DESCRIPTION("glTF 2.0 reader")
		GF_FS_SET_HELP("This filter reads glTF 2.0 models (GLB, or glTF with its data inside) and gives them as they are in memory to the filter that draws 3D models, as a picture or as an interactive scene.")
			.private_size = sizeof(GF_MeshDmxCtx),
	.flags = GF_FS_REG_HIDE_WEIGHT,
	SETCAPS(GltfDmxCaps),
	.configure_pid = gltfdmx_configure_pid,
	.process = gltfdmx_process,
	.process_event = gltfdmx_process_event,
	.finalize = gltfdmx_finalize,
};

const GF_FilterRegister *EMSCRIPTEN_KEEPALIVE gltfdmx_register(GF_FilterSession *session)
{
	return &GltfDmxRegister;
}

#include "filter_register.h"
__attribute__((constructor))
void register_gltfdmx(void)
{
	gf_filter_auto_register("gltfdmx", gltfdmx_register);
}
