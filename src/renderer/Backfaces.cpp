#include "common.h"

#ifdef FIX_BUGS

#include "Backfaces.h"
#include "ModelInfo.h"
#include "Object.h"
#include "Ped.h"

// A lot of Vice City's map is modelled single-sided where it should not be - a fence with no
// back, a pane of glass, a pool surface, a billboard, a palm frond. The engine draws the world
// with back-face culling on, so from the wrong side those faces are simply gone: the palm's
// shadow lies on the grass with no crown above it (see baa7c750, where the Xbox vegetation made
// this unmissable because the console halved every leaf).
//
// The blunt cure already in the tree is the BackfaceCulling ini switch, which turns culling off
// for the ENTIRE world - it costs fill rate everywhere and exposes the inside of everything that
// was modelled correctly. This is the per-model version.
//
// The list is the [DrawBackfaces] section of SilentPatch's own SilentPatchVC.ini (MIT), and
// their comment names its provenance: DrawBackfaces.txt as shipped by the MOBILE ports. So this
// is Rockstar's own list of what they had to stop culling, not anybody's guess. `mall_hardware`
// is in their file commented out and stays out here.
//
// Held as a bitset over model ids rather than a flag on CBaseModelInfo, which has no spare byte
// and a VALIDATE_SIZE on it.
static const char *DrawBackfacesModels[] = {
	"4x4racecotop2", "4x4signstop", "ammu_windows1", "ap_barriergate1",
	"ap_barriergate2", "ap_barriergate3", "ap_billboards1", "ap_billboards2",
	"ap_billboards3", "ap_gatesA", "ap_gatesB", "ap_hookerinn1",
	"ap_hotelpool", "ap_roadsigns1_02", "ap_seahangstuft", "ap_seaplanedock1",
	"ap_stairsout04", "ap_wallfence5", "basketballcourt05", "bb_pooltable1_01",
	"biker_bar_exterior", "bikeshop_glass2", "BillBd04", "BillBd1",
	"BillBd2", "BillBd3", "bnk_main_rework", "bnk_man_ofc",
	"bnk_man_ofc01", "bodyarmour", "bouy", "buldingsite1",
	"carsontrack", "car_fucko03", "chairsntable", "chairsntableml",
	"ci_alights1_01", "ci_astudlights", "ci_backlot1", "ci_backlot2",
	"ci_backlot3", "ci_backlotprops1", "ci_backlotprops2", "ci_backlotprops3",
	"ci_blights1_01", "ci_camera1_01", "ci_extertank", "ci_flatprop01",
	"ci_flatprop02", "ci_fountain", "ci_industrial1", "ci_lander",
	"ci_lights1_01", "ci_manintstuff", "ci_mansion1", "ci_offices",
	"ci_pornset1", "ci_redhead1_01", "ci_tankship", "ci_watertank",
	"ci_windmach", "club_exterior06", "cl_curtains", "cl_tbl_chait_tmp",
	"cl_tbl_chait_tmpb", "cl_yachtmdl", "cof_bardetail", "cof_extwindw",
	"concerth06", "concerth07", "concerth08", "concerth10",
	"concerth12", "concerth27", "concerth29", "concerth56",
	"cop_mainroom", "deco_polbuild", "deli_exterior_front", "destruct03",
	"destruct04", "destruct05", "destruct1", "destruct2",
	"dk_paynspray", "docks10rail", "docks40", "docksware01",
	"doc_crane_cab04", "doontoon32", "doontoon54", "doontoon65",
	"doontoon_22_b", "doontoon_shops", "doontoon_top03", "doontoon_top06",
	"doontoon_top07", "doublestreetlght1", "dow_pizzaplacedt", "drugstoreext",
	"drugstoreint", "fence01", "fire_hydrant", "fuckedcars01",
	"fuckedcars02", "fuckedcars03", "fuckedcars04", "fuckedcars05",
	"fuckedcars06", "ggneonsign2", "haitgangshop", "haiticar08",
	"haiticar09", "haiticar10", "haiticar12", "haiticar13",
	"hai_houses27", "havbuild", "hav_car_show_out", "hav_car_show_out2",
	"hogans_alley_b", "hospital", "hot_room317", "hot_trans1",
	"htl_dco_chair03_dy", "htl_dco_chair03_nt", "ht_kb_couch1_dy", "ht_kb_couch1_nt",
	"ht_mainfloor_dy", "ht_mainfloor_nt", "instruments", "kb_chr_tbl_test",
	"kickbannerstart01", "kickbus03", "kickcar06", "kickcar17",
	"kickcar23", "kickcar28", "kickcar3", "kickcar36",
	"lampost_coast", "lamppost1", "lamppost2", "lamppost3",
	"lhaitnewbt", "lha_carfence", "lhbuild034", "lhcargo",
	"lhroofst01", "lhroofst18", "lh_buildingg1", "lh_buildingg3",
	"lh_icecream02", "lh_misc02", "lh_philsext", "lh_philsint",
	"lh_pizzaplace", "lh_taxifirm01", "litharoada2", "litharoada3",
	"lithit14", "lithitsjm", "loopbig", "looplop2",
	"lw_lights", "lw_roombitsb", "MALLUNDER", "mall_ammu",
	"mall_ammuwin", "manmrgbase1", "mansion1b", "mansion1gardens",
	"Mansion2c", "mansion2_b", "mansion3a", "mans_merge03",
	"man_backside", "man_backside2", "man_build03", "man_frntstepGD",
	"man_monitor_base", "miamiland037", "miamiland170", "miamiland172",
	"miamiland174", "miamiland179", "miamiland180", "mlamppost",
	"mlnorthmalllftex", "mlobjects_n", "mlrecords", "ml_cofcounter1",
	"ml_coffee_dsk", "ml_gap", "ml_jewellers", "ml_planterbed",
	"ml_record", "mob_mobroom2", "MTraffic1", "MTraffic2",
	"MTraffic3", "MTraffic4", "nbchwbridge", "nbdecoshop01",
	"nbecland09", "nbec_divingbds", "nbhotel02", "nbhotel08",
	"nbnorthmallext1", "nbtgardoor", "nbtshopfronts01", "nbt_apartpool01",
	"nbt_apartpool02", "nbt_apartpool03", "nbt_balcony02", "nbt_balcony03",
	"nbt_balcony05", "nbt_hotel01", "nbt_hotel06balcony", "nbt_htlpiswr01",
	"nbt_htlpiswr02", "nbt_htlpoolbar01", "nbt_pizzaplace", "nbt_rooftopstart",
	"newbuild01", "nhaiticar13", "nmalloutside", "npw_press1_02",
	"oceanroad04", "od_bighotcons", "od_bighotpool", "od_chariot",
	"od_clevelander_dy", "od_clevelander_nt", "od_clubneon", "od_divingbds",
	"od_lightbeam", "od_lightext", "od_lightint", "od_pelican2_nt",
	"od_pelican_nt", "od_walkway2", "od_walkway3", "od_wtlegs",
	"parktable1", "plank1", "plankk2", "poolwaterwshs",
	"pot_02", "pw_priint", "rafelneonsgn", "RoosbrgeStart_r_dt",
	"RoosbrgeStart_r_nt", "scarinterior1", "seveneleven", "shpfrnts03rail02",
	"sjmbigsig", "sjmbigsig2", "sjmbigsign01", "sjmbigsign02",
	"sjmcoast", "sjmfsthus", "sjmhoose", "sjmkhus",
	"spad_water", "spad_watr1", "starbits06", "starbits17",
	"starbits22", "starbits24", "starbits49", "starbits50",
	"starbits51", "starblocks03", "stObject23", "stPOOLw1",
	"stpoolwater", "stPOOLWATER02", "stPOOLWATER5", "streetlamp1",
	"streetlamp2", "stripback", "stripinterupside", "strpclubsigns1",
	"telgrphpole02", "trafficlight1", "washbuild018", "washbuild030",
	"washbuild033", "washbuild200", "washbuild206", "washgasneon",
	"washgasneon01", "washgasneon02", "washgaspump", "washmallwater",
	"washotelneon1", "wash_ammu", "wash_hardwares", "wash_hardwindow",
	"woshmalneon2", "wshbuildws06", "wshbuildws20", "wshbuildws38",
	"wshbuildws40", "wshhotelwater1", "wshmallneon", "wshnrthpstr02",
	"wshnrthpstr03", "wshnrthpstr05", "wshnrthpstr07", "wshnrthpstr1",
	"wshsthpstr02", "wshsthpstr04", "wshsthpstr05", "wshxrefhirise1",
	"wshxrefhse2",
};

static uint8 ms_drawBackfaces[(MODELINFOSIZE+7)/8];

void
InitDrawBackfaces(void)
{
	int found = 0;
	memset(ms_drawBackfaces, 0, sizeof(ms_drawBackfaces));
	for(uint32 i = 0; i < ARRAY_SIZE(DrawBackfacesModels); i++){
		int id = -1;
		CModelInfo::GetModelInfo(DrawBackfacesModels[i], &id);
		// A name that is not in this install's IDEs is not an error - the list covers the
		// stock map and a modded one may have dropped a model.
		if(id >= 0 && id < MODELINFOSIZE){
			ms_drawBackfaces[id>>3] |= 1 << (id&7);
			found++;
		}
	}
	// Printed because a name table that resolves nothing looks exactly like one that works.
	debug("DrawBackfaces: %d of %d models found\n", found, (int)ARRAY_SIZE(DrawBackfacesModels));
}

bool
ModelDrawsBackfaces(int32 id)
{
	if(id < 0 || id >= MODELINFOSIZE)
		return false;
	return !!(ms_drawBackfaces[id>>3] & (1 << (id&7)));
}

bool
EntityDrawsBackfaces(CEntity *e)
{
	// Vehicles switch their own cull mode in CRenderer::RenderOneNonRoad, before and after the
	// alpha pass - leave them alone or the restore would fight this.
	if(e->IsVehicle())
		return false;
	if(ModelDrawsBackfaces(e->GetModelIndex()))
		return true;
	// A ped is a skinned clump with no back faces to spare anywhere; the seams show through
	// hair, coats and skirts from behind.
	if(e->IsPed())
		return true;
	// A panel that came off a car in a crash. Same test CObject::Render uses to decide the
	// thing is wearing vehicle colours: it is one side of a car body, and the inside of it
	// faces you half the time it is tumbling.
	if(e->IsObject()){
		CObject *o = (CObject*)e;
		if(o->m_nRefModelIndex != -1 && o->ObjectCreatedBy == TEMP_OBJECT && o->bUseVehicleColours)
			return true;
	}
	return false;
}

#endif	// FIX_BUGS
