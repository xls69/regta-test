#include "common.h"

#ifdef RW_VULKAN
#include "main.h"
#include "RwHelper.h"
#include "Lights.h"
#include "Timecycle.h"
#include "FileMgr.h"
#include "Clock.h"
#include "Weather.h"
#include "TxdStore.h"
#include "Renderer.h"
#include "World.h"
#include "custompipes.h"

#ifdef EXTENDED_PIPELINES

#ifndef LIBRW
#error "Need librw for EXTENDED_PIPELINES"
#endif

// The Vulkan twin of custompipes_gl.cpp, deliberately line for line where it can
// be: the two must draw the same picture, and two files that read alike are two
// files that can be diffed when they do not.
//
// The one structural difference is where a uniform lives. GL3 registers its own by
// name and sets them one at a time; here a game pipeline gets a block of vec4
// slots (set 3, binding 2 - see user.glsl), and the slot numbers below are the
// contract between this file and the shaders.

namespace CustomPipes {

enum {
	SLOT_LIGHTMAP = 0,	// world
	SLOT_REFLPROPS = 1,	// vehicle, gloss
	SLOT_EYE = 2,		// vehicle, gloss
	SLOT_VIEWVEC = 3,	// rim
	SLOT_RIMDATA = 4,	// rim
	SLOT_RAMPSTART = 5,	// rim
	SLOT_RAMPEND = 6,	// rim
	SLOT_SPECDIR = 7,	// vehicle, five of them
	SLOT_SPECCOLOR = 12	// vehicle, five of them
};

/*
 * Neo Vehicle pipe
 */

rw::vulkan::Shader *neoVehicleShader;

static void
uploadSpecLights(void)
{
	rw::RGBAf colors[1 + NUMEXTRADIRECTIONALS];
	struct {
		rw::V3d dir;
		float power;
	} dirs[1 + NUMEXTRADIRECTIONALS];
	memset(colors, 0, sizeof(colors));
	memset(dirs, 0, sizeof(dirs));
	for(int i = 0; i < 1+NUMEXTRADIRECTIONALS; i++)
		dirs[i].power = 1.0f;
	float power = Power.Get();
	Color speccol = SpecColor.Get();
	colors[0].red = speccol.r;
	colors[0].green = speccol.g;
	colors[0].blue = speccol.b;
	dirs[0].dir = pDirect->getFrame()->getLTM()->at;
	dirs[0].power = power;
	for(int i = 0; i < NUMEXTRADIRECTIONALS; i++){
		if(pExtraDirectionals[i]->getFlags() & rw::Light::LIGHTATOMICS){
			colors[1+i] = pExtraDirectionals[i]->color;
			dirs[1+i].dir = pExtraDirectionals[i]->getFrame()->getLTM()->at;
			dirs[1+i].power = power*2.0f;
		}
	}
	rw::vulkan::setUserParams(SLOT_SPECDIR, 1 + NUMEXTRADIRECTIONALS, (float*)&dirs);
	rw::vulkan::setUserParams(SLOT_SPECCOLOR, 1 + NUMEXTRADIRECTIONALS, (float*)&colors);
}

static void
vehicleRenderCB(rw::Atomic *atomic, rw::vulkan::InstanceDataHeader *header)
{
	using namespace rw;
	using namespace rw::vulkan;

	// TODO: make this less of a kludge
	if(VehiclePipeSwitch == VEHICLEPIPE_MATFX){
		matFXGlobals.pipelines[rw::platform]->render(atomic);
		return;
	}

	Material *m;

	rw::uint32 flags = atomic->geometry->flags;
	setWorldMatrix(atomic->getFrame()->getLTM());
	setLights(atomic);

	beginCustomAtomic(header);

	InstanceData *inst = header->inst;
	rw::uint32 n = header->numMeshes;

	neoVehicleShader->use();

	V3d eyePos = rw::engine->currentCamera->getFrame()->getLTM()->pos;
	float eye[4] = { eyePos.x, eyePos.y, eyePos.z, 0.0f };
	setUserParams(SLOT_EYE, 1, eye);

	uploadSpecLights();

	float reflProps[4];
	reflProps[0] = Fresnel.Get();
	reflProps[1] = SpecColor.Get().a;

	setTexture(1, EnvMapTex);

	SetRenderState(SRCBLEND, BLENDONE);

	while(n--){
		m = inst->material;

		setMaterial(flags, m->color, m->surfaceProps);

		setTexture(0, m->texture);

		rw::SetRenderState(VERTEXALPHA, inst->vertexAlpha || m->color.alpha != 0xFF);

		reflProps[2] = m->surfaceProps.specular * VehicleShininess;
		reflProps[3] = m->surfaceProps.specular == 0.0f ? 0.0f : VehicleSpecularity;
		setUserParams(SLOT_REFLPROPS, 1, reflProps);

		drawCustom(header, inst);
		inst++;
	}

	setTexture(1, nil);

	SetRenderState(SRCBLEND, BLENDSRCALPHA);
}

void
CreateVehiclePipe(void)
{
	using namespace rw;
	using namespace rw::vulkan;

	if(CFileMgr::LoadFile("neo/carTweakingTable.dat", work_buff, sizeof(work_buff), "r") <= 0)
		printf("Error: couldn't open 'neo/carTweakingTable.dat'\n");
	else{
		char *fp = (char*)work_buff;
		fp = ReadTweakValueTable(fp, Fresnel);
		fp = ReadTweakValueTable(fp, Power);
		fp = ReadTweakValueTable(fp, DiffColor);
		fp = ReadTweakValueTable(fp, SpecColor);
	}

	{
#include "shaders/obj/neoVehicle_vk_vert.inc"
#include "shaders/obj/neoVehicle_vk_frag.inc"
	neoVehicleShader = Shader::create(neoVehicle_vk_vert_spv, sizeof(neoVehicle_vk_vert_spv),
		neoVehicle_vk_frag_spv, sizeof(neoVehicle_vk_frag_spv), LAYOUT_OBJ);
	assert(neoVehicleShader);
	}

	rw::vulkan::ObjPipeline *pipe = rw::vulkan::ObjPipeline::create();
	pipe->instanceCB = rw::vulkan::defaultInstanceCB;
	pipe->uninstanceCB = nil;
	pipe->renderCB = vehicleRenderCB;
	vehiclePipe = pipe;
}

void
DestroyVehiclePipe(void)
{
	neoVehicleShader->destroy();
	neoVehicleShader = nil;

	((rw::vulkan::ObjPipeline*)vehiclePipe)->destroy();
	vehiclePipe = nil;
}

/*
 * Neo World pipe
 */

rw::vulkan::Shader *neoWorldShader;

static void
worldRenderCB(rw::Atomic *atomic, rw::vulkan::InstanceDataHeader *header)
{
	using namespace rw;
	using namespace rw::vulkan;

	if(!LightmapEnable){
		vulkan::defaultRenderCB(atomic, header);
		return;
	}

	Material *m;

	setWorldMatrix(atomic->getFrame()->getLTM());
	setLights(atomic);

	beginCustomAtomic(header);

	InstanceData *inst = header->inst;
	rw::uint32 n = header->numMeshes;

	neoWorldShader->use();

	float lightfactor[4];

	while(n--){
		m = inst->material;

		if(MatFX::getEffects(m) == MatFX::DUAL){
			MatFX *matfx = MatFX::get(m);
			Texture *dualtex = matfx->getDualTexture();
			if(dualtex == nil)
				goto notex;
			setTexture(1, dualtex);
			lightfactor[0] = lightfactor[1] = lightfactor[2] = WorldLightmapBlend.Get()*LightmapMult;
		}else{
		notex:
			setTexture(1, nil);
			lightfactor[0] = lightfactor[1] = lightfactor[2] = 0.0f;
		}
		lightfactor[3] = m->color.alpha/255.0f;
		setUserParams(SLOT_LIGHTMAP, 1, lightfactor);

		RGBA color = { 255, 255, 255, m->color.alpha };
		setMaterial(rw::Geometry::MODULATE, color, m->surfaceProps);

		setTexture(0, m->texture);

		rw::SetRenderState(VERTEXALPHA, inst->vertexAlpha || m->color.alpha != 0xFF);

		drawCustom(header, inst);
		inst++;
	}
	setTexture(1, nil);
}

void
CreateWorldPipe(void)
{
	using namespace rw;
	using namespace rw::vulkan;

	if(CFileMgr::LoadFile("neo/worldTweakingTable.dat", work_buff, sizeof(work_buff), "r") <= 0)
		printf("Error: couldn't open 'neo/worldTweakingTable.dat'\n");
	else
		ReadTweakValueTable((char*)work_buff, WorldLightmapBlend);

	{
#include "shaders/obj/default_UV2_vk_vert.inc"
#include "shaders/obj/neoWorldIII_vk_frag.inc"
	neoWorldShader = Shader::create(default_UV2_vk_vert_spv, sizeof(default_UV2_vk_vert_spv),
		neoWorldIII_vk_frag_spv, sizeof(neoWorldIII_vk_frag_spv), LAYOUT_OBJ);
	assert(neoWorldShader);
	}

	rw::vulkan::ObjPipeline *pipe = rw::vulkan::ObjPipeline::create();
	pipe->instanceCB = rw::vulkan::defaultInstanceCB;
	pipe->uninstanceCB = nil;
	pipe->renderCB = worldRenderCB;
	worldPipe = pipe;
}

void
DestroyWorldPipe(void)
{
	neoWorldShader->destroy();
	neoWorldShader = nil;

	((rw::vulkan::ObjPipeline*)worldPipe)->destroy();
	worldPipe = nil;
}

/*
 * Neo Gloss pipe
 */

rw::vulkan::Shader *neoGlossShader;

static void
glossRenderCB(rw::Atomic *atomic, rw::vulkan::InstanceDataHeader *header)
{
	using namespace rw;
	using namespace rw::vulkan;

	worldRenderCB(atomic, header);
	if(!GlossEnable)
		return;

	Material *m;

	beginCustomAtomic(header);

	InstanceData *inst = header->inst;
	rw::uint32 n = header->numMeshes;

	neoGlossShader->use();

	V3d eyePos = rw::engine->currentCamera->getFrame()->getLTM()->pos;
	float eye[4] = { eyePos.x, eyePos.y, eyePos.z, 0.0f };
	setUserParams(SLOT_EYE, 1, eye);
	float reflProps[4];
	reflProps[0] = GlossMult;
	reflProps[1] = 0.0f;
	reflProps[2] = 0.0f;
	reflProps[3] = 0.0f;
	setUserParams(SLOT_REFLPROPS, 1, reflProps);

	SetRenderState(VERTEXALPHA, TRUE);
	SetRenderState(SRCBLEND, BLENDONE);
	SetRenderState(DESTBLEND, BLENDONE);
	SetRenderState(ZWRITEENABLE, FALSE);
	SetRenderState(ALPHATESTFUNC, ALPHAALWAYS);

	while(n--){
		m = inst->material;

		RGBA color = { 255, 255, 255, m->color.alpha };
		setMaterial(rw::Geometry::MODULATE, color, m->surfaceProps);

		if(m->texture){
			Texture *tex = GetGlossTex(m);
			if(tex){
				setTexture(0, tex);
				drawCustom(header, inst);
			}
		}
		inst++;
	}

	SetRenderState(ZWRITEENABLE, TRUE);
	SetRenderState(ALPHATESTFUNC, ALPHAGREATEREQUAL);
	SetRenderState(SRCBLEND, BLENDSRCALPHA);
	SetRenderState(DESTBLEND, BLENDINVSRCALPHA);
}

void
CreateGlossPipe(void)
{
	using namespace rw;
	using namespace rw::vulkan;

	{
#include "shaders/obj/neoGloss_vk_vert.inc"
#include "shaders/obj/neoGloss_vk_frag.inc"
	neoGlossShader = Shader::create(neoGloss_vk_vert_spv, sizeof(neoGloss_vk_vert_spv),
		neoGloss_vk_frag_spv, sizeof(neoGloss_vk_frag_spv), LAYOUT_OBJ);
	assert(neoGlossShader);
	}

	rw::vulkan::ObjPipeline *pipe = rw::vulkan::ObjPipeline::create();
	pipe->instanceCB = rw::vulkan::defaultInstanceCB;
	pipe->uninstanceCB = nil;
	pipe->renderCB = glossRenderCB;
	glossPipe = pipe;
}

void
DestroyGlossPipe(void)
{
	neoGlossShader->destroy();
	neoGlossShader = nil;

	((rw::vulkan::ObjPipeline*)glossPipe)->destroy();
	glossPipe = nil;
}

/*
 * Neo Rim pipes
 */

rw::vulkan::Shader *neoRimShader;
rw::vulkan::Shader *neoRimSkinShader;

static void
uploadRimData(bool enable)
{
	using namespace rw;
	using namespace rw::vulkan;

	V3d viewVec = rw::engine->currentCamera->getFrame()->getLTM()->at;
	float vv[4] = { viewVec.x, viewVec.y, viewVec.z, 0.0f };
	setUserParams(SLOT_VIEWVEC, 1, vv);
	float rimData[4];
	rimData[0] = Offset.Get();
	rimData[1] = Scale.Get();
	if(enable)
		rimData[2] = Scaling.Get()*RimlightMult;
	else
		rimData[2] = 0.0f;
	rimData[3] = 0.0f;
	setUserParams(SLOT_RIMDATA, 1, rimData);
	Color col = RampStart.Get();
	setUserParams(SLOT_RAMPSTART, 1, (float*)&col);
	col = RampEnd.Get();
	setUserParams(SLOT_RAMPEND, 1, (float*)&col);
}

static void
rimSkinRenderCB(rw::Atomic *atomic, rw::vulkan::InstanceDataHeader *header)
{
	using namespace rw;
	using namespace rw::vulkan;

	if(!RimlightEnable){
		vulkan::skinRenderCB(atomic, header);
		return;
	}

	Material *m;

	rw::uint32 flags = atomic->geometry->flags;
	setWorldMatrix(atomic->getFrame()->getLTM());
	setLights(atomic);

	beginCustomAtomic(header);

	InstanceData *inst = header->inst;
	rw::uint32 n = header->numMeshes;

	neoRimSkinShader->use();

	uploadRimData(atomic->geometry->flags & Geometry::LIGHT);

	uploadSkinMatrices(atomic);

	while(n--){
		m = inst->material;

		setMaterial(flags, m->color, m->surfaceProps);

		setTexture(0, m->texture);

		rw::SetRenderState(VERTEXALPHA, inst->vertexAlpha || m->color.alpha != 0xFF);

		drawCustom(header, inst);
		inst++;
	}
}

static void
rimRenderCB(rw::Atomic *atomic, rw::vulkan::InstanceDataHeader *header)
{
	using namespace rw;
	using namespace rw::vulkan;

	if(!RimlightEnable){
		vulkan::defaultRenderCB(atomic, header);
		return;
	}

	Material *m;

	rw::uint32 flags = atomic->geometry->flags;
	setWorldMatrix(atomic->getFrame()->getLTM());
	setLights(atomic);

	beginCustomAtomic(header);

	InstanceData *inst = header->inst;
	rw::uint32 n = header->numMeshes;

	neoRimShader->use();

	uploadRimData(atomic->geometry->flags & Geometry::LIGHT);

	while(n--){
		m = inst->material;

		setMaterial(flags, m->color, m->surfaceProps);

		setTexture(0, m->texture);

		rw::SetRenderState(VERTEXALPHA, inst->vertexAlpha || m->color.alpha != 0xFF);

		drawCustom(header, inst);
		inst++;
	}
}

void
CreateRimLightPipes(void)
{
	using namespace rw::vulkan;

	if(CFileMgr::LoadFile("neo/rimTweakingTable.dat", work_buff, sizeof(work_buff), "r") <= 0)
		printf("Error: couldn't open 'neo/rimTweakingTable.dat'\n");
	else{
		char *fp = (char*)work_buff;
		fp = ReadTweakValueTable(fp, RampStart);
		fp = ReadTweakValueTable(fp, RampEnd);
		fp = ReadTweakValueTable(fp, Offset);
		fp = ReadTweakValueTable(fp, Scale);
		fp = ReadTweakValueTable(fp, Scaling);
	}

	// Both rim shaders draw through librw's own fragment shader, as they do on
	// GL3 (simple.frag there): a nil fragment module means the built-in one for
	// the layout.
	{
#include "shaders/obj/neoRimSkin_vk_vert.inc"
	neoRimSkinShader = Shader::create(neoRimSkin_vk_vert_spv, sizeof(neoRimSkin_vk_vert_spv),
		nil, 0, LAYOUT_SKIN);
	assert(neoRimSkinShader);
	}

	{
#include "shaders/obj/neoRim_vk_vert.inc"
	neoRimShader = Shader::create(neoRim_vk_vert_spv, sizeof(neoRim_vk_vert_spv),
		nil, 0, LAYOUT_OBJ);
	assert(neoRimShader);
	}

	rw::vulkan::ObjPipeline *pipe = rw::vulkan::ObjPipeline::create();
	pipe->instanceCB = rw::vulkan::defaultInstanceCB;
	pipe->uninstanceCB = nil;
	pipe->renderCB = rimRenderCB;
	rimPipe = pipe;

	pipe = rw::vulkan::ObjPipeline::create();
	pipe->instanceCB = rw::vulkan::skinInstanceCB;
	pipe->uninstanceCB = nil;
	pipe->renderCB = rimSkinRenderCB;
	rimSkinPipe = pipe;
}

void
DestroyRimLightPipes(void)
{
	neoRimShader->destroy();
	neoRimShader = nil;

	neoRimSkinShader->destroy();
	neoRimSkinShader = nil;

	((rw::vulkan::ObjPipeline*)rimPipe)->destroy();
	rimPipe = nil;

	((rw::vulkan::ObjPipeline*)rimSkinPipe)->destroy();
	rimSkinPipe = nil;
}

// GL3 registers its uniforms by name here. This backend has no registry: a game
// pipeline's uniforms are the numbered slots at the top of this file, and the
// shaders read them by the same numbers.
void
CustomPipeRegisterVK(void)
{
}

}

#endif

#ifdef NEW_RENDERER
#ifndef LIBRW
#error "Need librw for NEW_PIPELINES"
#endif

// The deferred building pass of the new renderer, the Vulkan twin of the GL3 one.
// Same structure, same order; only the calls into the backend differ, and they
// differ the same way the Neo pipes above do.

namespace WorldRender
{

struct BuildingInst
{
	rw::Matrix matrix;
	rw::vulkan::InstanceDataHeader *instHeader;
	// GTA III's world pipe remembers the cull mode and puts it back before it
	// draws - reVC's does not, and the two games' GL pipes differ in exactly this.
	// The Vulkan twin has to follow ITS game, not the file it was copied from.
	uint32 cullMode;
	uint8 fadeAlpha;
	bool lighting;
};
BuildingInst blendInsts[3][2000];
int numBlendInsts[3];

static RwRGBAReal black;

static bool
IsTextureTransparent(RwTexture *tex)
{
	if(tex == nil || tex->raster == nil)
		return false;
	return PLUGINOFFSET(rw::vulkan::VulkanRaster, tex->raster, rw::vulkan::nativeRasterOffset)->hasAlpha;
}

// Render all opaque meshes and put atomics that needs blending
// into the deferred list.
void
AtomicFirstPass(RpAtomic *atomic, int pass)
{
	using namespace rw;
	using namespace rw::vulkan;

	BuildingInst *building = &blendInsts[pass][numBlendInsts[pass]];

	atomic->getPipeline()->instance(atomic);
	building->instHeader = (vulkan::InstanceDataHeader*)atomic->geometry->instData;
	assert(building->instHeader != nil);
	assert(building->instHeader->platform == PLATFORM_VULKAN);
	building->fadeAlpha = 255;
	building->lighting = !!(atomic->geometry->flags & rw::Geometry::LIGHT);
	building->cullMode = rw::GetRenderState(rw::CULLMODE);
	rw::uint32 flags = atomic->geometry->flags;

	WorldLights lights;
	lights.numAmbients = 1;
	lights.numDirectionals = 0;
	lights.numLocals = 0;
	if(building->lighting)
		lights.ambient = pAmbient->color;
	else
		lights.ambient = black;

	bool setupDone = false;
	bool defer = false;
	building->matrix = *atomic->getFrame()->getLTM();

	InstanceData *inst = building->instHeader->inst;
	for(rw::uint32 i = 0; i < building->instHeader->numMeshes; i++, inst++){
		Material *m = inst->material;

		if(inst->vertexAlpha || m->color.alpha != 255 ||
		   IsTextureTransparent(m->texture)){
			defer = true;
			continue;
		}

		// alright we're rendering this atomic
		if(!setupDone){
			rw::SetRenderState(rw::CULLMODE, building->cullMode);
			useShader(nil);	// the built-in object shader
			setWorldMatrix(&building->matrix);
			beginCustomAtomic(building->instHeader);
			setLights(&lights);
			setupDone = true;
		}

		setMaterial(flags, m->color, m->surfaceProps);

		setTexture(0, m->texture);

		drawCustom(building->instHeader, inst);
	}
	if(defer)
		numBlendInsts[pass]++;
}

void
AtomicFullyTransparent(RpAtomic *atomic, int pass, int fadeAlpha)
{
	using namespace rw;
	using namespace rw::vulkan;

	BuildingInst *building = &blendInsts[pass][numBlendInsts[pass]];

	atomic->getPipeline()->instance(atomic);
	building->instHeader = (vulkan::InstanceDataHeader*)atomic->geometry->instData;
	assert(building->instHeader != nil);
	assert(building->instHeader->platform == PLATFORM_VULKAN);
	building->fadeAlpha = fadeAlpha;
	building->lighting = !!(atomic->geometry->flags & rw::Geometry::LIGHT);
	building->cullMode = rw::GetRenderState(rw::CULLMODE);
	building->matrix = *atomic->getFrame()->getLTM();
	numBlendInsts[pass]++;
}

void
RenderBlendPass(int pass)
{
	using namespace rw;
	using namespace rw::vulkan;
	// RE3_NEWRENDER=1: how many atomics the deferred path actually held back this
	// pass. A fixture that turns the leeds-like renderer on and photographs the same
	// street measures nothing without this: at the test site the difference between
	// on and off sat at the noise floor, and "the backends agree" would have been a
	// statement about two frames that never went through the renderer at all.
#ifdef RE3_DEVTOOLS
	{
		static int32 on = -1;
		if(on < 0) on = getenv("RE3_NEWRENDER") != nil;
		static uint32 said[3];
		if(on && pass >= 0 && pass < 3 && said[pass] < 3){
			said[pass]++;
			printf("[NewRender] pass %d holds %d atomics\n", pass, numBlendInsts[pass]);
			fflush(stdout);
		}
	}
#endif

	useShader(nil);	// the built-in object shader
	WorldLights lights;
	lights.numAmbients = 1;
	lights.numDirectionals = 0;
	lights.numLocals = 0;

	int i;
	for(i = 0; i < numBlendInsts[pass]; i++){
		BuildingInst *building = &blendInsts[pass][i];

		rw::SetRenderState(rw::CULLMODE, building->cullMode);
		beginCustomAtomic(building->instHeader);
		setWorldMatrix(&building->matrix);
		if(building->lighting)
			lights.ambient = pAmbient->color;
		else
			lights.ambient = black;
		setLights(&lights);

		InstanceData *inst = building->instHeader->inst;
		for(rw::uint32 j = 0; j < building->instHeader->numMeshes; j++, inst++){
			Material *m = inst->material;
			if(!inst->vertexAlpha && m->color.alpha == 255 && !IsTextureTransparent(m->texture) && building->fadeAlpha == 255)
				continue;	// already done this one

			rw::RGBA color = m->color;
			color.alpha = (color.alpha * building->fadeAlpha)/255;
			// always modulate here
			setMaterial(rw::Geometry::MODULATE, color, m->surfaceProps);

			setTexture(0, m->texture);

			drawCustom(building->instHeader, inst);
		}
	}
}

}
#endif

#endif
