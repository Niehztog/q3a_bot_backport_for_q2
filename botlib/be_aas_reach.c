/*
===========================================================================
Copyright (C) 1999-2005 Id Software, Inc.

This file is part of Quake III Arena source code.

Quake III Arena source code is free software; you can redistribute it
and/or modify it under the terms of the GNU General Public License as
published by the Free Software Foundation; either version 2 of the License,
or (at your option) any later version.

Quake III Arena source code is distributed in the hope that it will be
useful, but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with Quake III Arena source code; if not, write to the Free Software
Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301  USA
===========================================================================
*/

/*****************************************************************************
 * name:		be_aas_reach.c
 *
 * desc:		reachability calculations
 *
 * $Archive: /MissionPack/code/botlib/be_aas_reach.c $
 *
 *****************************************************************************/

#include "../game_q3/q_shared.h"
#include "l_log.h"
#include "l_memory.h"
#include "l_script.h"
#include "l_libvar.h"
#include "l_precomp.h"
#include "l_struct.h"
#include "aasfile.h"
#include "../game_q3/botlib.h"
#include "../game_q3/be_aas.h"
#include "be_aas_funcs.h"
#include "be_aas_def.h"

extern int Sys_MilliSeconds(void);


extern botlib_import_t botimport;

//#define REACH_DEBUG

//NOTE: all travel times are in hundreth of a second
//maximum number of reachability links
#define AAS_MAX_REACHABILITYSIZE			65536
//number of areas reachability is calculated for each frame
#define REACHABILITYAREASPERCYCLE			15
//number of units reachability points are placed inside the areas
#define INSIDEUNITS							2
#define INSIDEUNITS_WALKEND					5
#define INSIDEUNITS_WALKSTART				0.1
#define INSIDEUNITS_WATERJUMP				15
//Q2: how far off a ladder a bot comes down that walked over the edge at its top
#define LADDER_FALLDIST						32
//area flag used for weapon jumping
#define AREA_WEAPONJUMP						8192	//valid area to weapon jump to
//number of reachabilities of each type
int reach_swim;			//swim
int reach_equalfloor;	//walk on floors with equal height
int reach_step;			//step up
int reach_walk;			//walk of step
int reach_barrier;		//jump up to a barrier
int reach_waterjump;	//jump out of water
int reach_walkoffledge;	//walk of a ledge
int reach_jump;			//jump
int reach_ladder;		//climb or descent a ladder
int reach_teleport;		//teleport
int reach_elevator;		//use an elevator
int reach_funcbob;		//use a func bob
int reach_grapple;		//grapple hook
int reach_doublejump;	//double jump
int reach_rampjump;		//ramp jump
int reach_strafejump;	//strafe jump (just normal jump but further)
int reach_rocketjump;	//rocket jump
int reach_bfgjump;		//bfg jump
int reach_jumppad;		//jump pads
//if true grapple reachabilities are skipped
int calcgrapplereach;
//linked reachability
typedef struct aas_lreachability_s
{
	int areanum;					//number of the reachable area
	int facenum;					//number of the face towards the other area
	int edgenum;					//number of the edge towards the other area
	vec3_t start;					//start point of inter area movement
	vec3_t end;						//end point of inter area movement
	int traveltype;					//type of travel required to get to the area
	unsigned short int traveltime;	//travel time of the inter area movement
	//
	struct aas_lreachability_s *next;
} aas_lreachability_t;
//temporary reachabilities
aas_lreachability_t *reachabilityheap;	//heap with reachabilities
aas_lreachability_t *nextreachability;	//next free reachability from the heap
aas_lreachability_t **areareachability;	//reachability links for every area
int numlreachabilities;

//===========================================================================
// returns the surface area of the given face
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
float AAS_FaceArea(aas_face_t *face)
{
	int i, edgenum, side;
	float total;
	vec_t *v;
	vec3_t d1, d2, cross;
	aas_edge_t *edge;

	edgenum = aasworld.edgeindex[face->firstedge];
	side = edgenum < 0;
	edge = &aasworld.edges[abs(edgenum)];
	v = aasworld.vertexes[edge->v[side]];

	total = 0;
	for (i = 1; i < face->numedges - 1; i++)
	{
		edgenum = aasworld.edgeindex[face->firstedge + i];
		side = edgenum < 0;
		edge = &aasworld.edges[abs(edgenum)];
		VectorSubtract(aasworld.vertexes[edge->v[side]], v, d1);
		VectorSubtract(aasworld.vertexes[edge->v[!side]], v, d2);
		CrossProduct(d1, d2, cross);
		total += 0.5 * VectorLength(cross);
	} //end for
	return total;
} //end of the function AAS_FaceArea
//===========================================================================
// returns the volume of an area
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
float AAS_AreaVolume(int areanum)
{
	int i, edgenum, facenum, side;
	vec_t d, a, volume;
	vec3_t corner;
	aas_plane_t *plane;
	aas_edge_t *edge;
	aas_face_t *face;
	aas_area_t *area;

	area = &aasworld.areas[areanum];
	facenum = aasworld.faceindex[area->firstface];
	face = &aasworld.faces[abs(facenum)];
	edgenum = aasworld.edgeindex[face->firstedge];
	edge = &aasworld.edges[abs(edgenum)];
	//
	VectorCopy(aasworld.vertexes[edge->v[0]], corner);

	//make tetrahedrons to all other faces
	volume = 0;
	for (i = 0; i < area->numfaces; i++)
	{
		facenum = abs(aasworld.faceindex[area->firstface + i]);
		face = &aasworld.faces[facenum];
		side = face->backarea != areanum;
		plane = &aasworld.planes[face->planenum ^ side];
		d = -(DotProduct (corner, plane->normal) - plane->dist);
		a = AAS_FaceArea(face);
		volume += d * a;
	} //end for

	volume /= 3;
	return volume;
} //end of the function AAS_AreaVolume
//===========================================================================
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
int AAS_BestReachableLinkArea(aas_link_t *areas)
{
	aas_link_t *link;

	for (link = areas; link; link = link->next_area)
	{
		if (AAS_AreaGrounded(link->areanum) || AAS_AreaSwim(link->areanum))
		{
			return link->areanum;
		} //end if
	} //end for
	//
	for (link = areas; link; link = link->next_area)
	{
		if (link->areanum) return link->areanum;
		//FIXME: this is a bad idea when the reachability is not yet
		// calculated when the level items are loaded
		if (AAS_AreaReachability(link->areanum))
			return link->areanum;
	} //end for
	return 0;
} //end of the function AAS_BestReachableLinkArea
//===========================================================================
//
// Parameter:			-
// Returns:				-
// Changes Globals:		-
//===========================================================================
int AAS_GetJumpPadInfo(int ent, vec3_t areastart, vec3_t absmins, vec3_t absmaxs, vec3_t velocity)
{
	int modelnum, ent2, i;
	float speed, height, gravity, time, dist, forward;
	vec3_t origin, angles, teststart, ent2origin;
	aas_trace_t trace;
	char model[MAX_EPAIRKEY];
	char target[MAX_EPAIRKEY], targetname[MAX_EPAIRKEY];

	//
	AAS_FloatForBSPEpairKey(ent, "speed", &speed);
	if (!speed) speed = 1000;
	VectorClear(angles);
	//get the mins, maxs and origin of the model
	AAS_ValueForBSPEpairKey(ent, "model", model, MAX_EPAIRKEY);
	if (model[0]) modelnum = atoi(model+1);
	else modelnum = 0;
	AAS_BSPModelMinsMaxsOrigin(modelnum, angles, absmins, absmaxs, origin);
	VectorAdd(origin, absmins, absmins);
	VectorAdd(origin, absmaxs, absmaxs);
	VectorAdd(absmins, absmaxs, origin);
	VectorScale (origin, 0.5, origin);

	//get the start areas
	VectorCopy(origin, teststart);
	teststart[2] += 64;
	trace = AAS_TraceClientBBox(teststart, origin, PRESENCE_CROUCH, -1);
	if (trace.startsolid)
	{
		botimport.Print(PRT_MESSAGE, "trigger_push start solid\n");
		VectorCopy(origin, areastart);
	} //end if
	else
	{
		VectorCopy(trace.endpos, areastart);
	} //end else
	areastart[2] += 0.125;
	//
	//AAS_DrawPermanentCross(origin, 4, 4);
	//get the target entity
	AAS_ValueForBSPEpairKey(ent, "target", target, MAX_EPAIRKEY);
	for (ent2 = AAS_NextBSPEntity(0); ent2; ent2 = AAS_NextBSPEntity(ent2))
	{
		if (!AAS_ValueForBSPEpairKey(ent2, "targetname", targetname, MAX_EPAIRKEY)) continue;
		if (!strcmp(targetname, target)) break;
	} //end for
	if (!ent2)
	{
		//Q2's trigger_push has no target: it sets the velocity of whatever
		//touches it to its movedir (from its angles) times speed * 10, which
		//the player move stores in shorts of 1/8 units ("speed" 1000 wraps)
		if (!target[0])
		{
			VectorClear(angles);
			if (!AAS_VectorForBSPEpairKey(ent, "angles", angles))
				AAS_FloatForBSPEpairKey(ent, "angle", &angles[1]);
			if (!angles[0] && angles[1] == -1 && !angles[2]) VectorSet(velocity, 0, 0, 1);
			else if (!angles[0] && angles[1] == -2 && !angles[2]) VectorSet(velocity, 0, 0, -1);
			else AngleVectors(angles, velocity, NULL, NULL);
			for (i = 0; i < 3; i++)
				velocity[i] = (short) (int) (velocity[i] * speed * 10 * 8) / 8.0f;
			return true;
		} //end if
		botimport.Print(PRT_MESSAGE, "trigger_push without target entity %s\n", target);
		return false;
	} //end if
	AAS_VectorForBSPEpairKey(ent2, "origin", ent2origin);
	//
	height = ent2origin[2] - origin[2];
	gravity = aassettings.phys_gravity;
	time = sqrt( height / ( 0.5 * gravity ) );
	if (!time)
	{
		botimport.Print(PRT_MESSAGE, "trigger_push without time\n");
		return false;
	} //end if
	// set s.origin2 to the push velocity
	VectorSubtract ( ent2origin, origin, velocity);
	dist = VectorNormalize( velocity);
	forward = dist / time;
	//FIXME: why multiply by 1.1
	forward *= 1.1f;
	VectorScale(velocity, forward, velocity);
	velocity[2] = time * gravity;
	return true;
} //end of the function AAS_GetJumpPadInfo
//===========================================================================
//
// Parameter:			-
// Returns:				-
// Changes Globals:		-
//===========================================================================
int AAS_BestReachableFromJumpPadArea(vec3_t origin, vec3_t mins, vec3_t maxs)
{
	int ent, bot_visualizejumppads, bestareanum;
	float volume, bestareavolume;
	vec3_t areastart, cmdmove, bboxmins, bboxmaxs;
	vec3_t absmins, absmaxs, velocity;
	aas_clientmove_t move;
	aas_link_t *areas, *link;
	char classname[MAX_EPAIRKEY];

#ifdef BSPC
	bot_visualizejumppads = 0;
#else
	bot_visualizejumppads = LibVarValue("bot_visualizejumppads", "0");
#endif
	VectorAdd(origin, mins, bboxmins);
	VectorAdd(origin, maxs, bboxmaxs);
	for (ent = AAS_NextBSPEntity(0); ent; ent = AAS_NextBSPEntity(ent))
	{
		if (!AAS_ValueForBSPEpairKey(ent, "classname", classname, MAX_EPAIRKEY)) continue;
		if (strcmp(classname, "trigger_push")) continue;
		//
		if (!AAS_GetJumpPadInfo(ent, areastart, absmins, absmaxs, velocity)) continue;
		//get the areas the jump pad brush is in
		areas = AAS_LinkEntityClientBBox(absmins, absmaxs, -1, PRESENCE_CROUCH);
		for (link = areas; link; link = link->next_area)
		{
			if (AAS_AreaJumpPad(link->areanum)) break;
		} //end for
		if (!link)
		{
			botimport.Print(PRT_MESSAGE, "trigger_push not in any jump pad area\n");
			AAS_UnlinkFromAreas(areas);
			continue;
		} //end if
		//
		//botimport.Print(PRT_MESSAGE, "found a trigger_push with velocity %f %f %f\n", velocity[0], velocity[1], velocity[2]);
		//
		VectorSet(cmdmove, 0, 0, 0);
		Com_Memset(&move, 0, sizeof(aas_clientmove_t));
		AAS_ClientMovementHitBBox(&move, -1, areastart, PRESENCE_NORMAL, false,
								velocity, cmdmove, 0, 30, 0.1f, bboxmins, bboxmaxs, bot_visualizejumppads);
		if (move.frames < 30)
		{
			bestareanum = 0;
			bestareavolume = 0;
			for (link = areas; link; link = link->next_area)
			{
				if (!AAS_AreaJumpPad(link->areanum)) continue;
				volume = AAS_AreaVolume(link->areanum);
				if (volume >= bestareavolume)
				{
					bestareanum = link->areanum;
					bestareavolume = volume;
				} //end if
			} //end if
			AAS_UnlinkFromAreas(areas);
			return bestareanum;
		} //end if
		AAS_UnlinkFromAreas(areas);
	} //end for
	return 0;
} //end of the function AAS_BestReachableFromJumpPadArea
//===========================================================================
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
int AAS_BestReachableArea(vec3_t origin, vec3_t mins, vec3_t maxs, vec3_t goalorigin)
{
	int areanum, i, j, k, l;
	aas_link_t *areas;
	vec3_t absmins, absmaxs;
	//vec3_t bbmins, bbmaxs;
	vec3_t start, end;
	aas_trace_t trace;

	if (!aasworld.loaded)
	{
		botimport.Print(PRT_ERROR, "AAS_BestReachableArea: aas not loaded\n");
		return 0;
	} //end if
	//find a point in an area
	VectorCopy(origin, start);
	areanum = AAS_PointAreaNum(start);
	//while no area found fudge around a little
	for (i = 0; i < 5 && !areanum; i++)
	{
		for (j = 0; j < 5 && !areanum; j++)
		{
			for (k = -1; k <= 1 && !areanum; k++)
			{
				for (l = -1; l <= 1 && !areanum; l++)
				{
					VectorCopy(origin, start);
					start[0] += (float) j * 4 * k;
					start[1] += (float) j * 4 * l;
					start[2] += (float) i * 4;
					areanum = AAS_PointAreaNum(start);
				} //end for
			} //end for
		} //end for
	} //end for
	//if an area was found
	if (areanum)
	{
		//drop client bbox down and try again
		VectorCopy(start, end);
		start[2] += 0.25;
		end[2] -= 50;
		trace = AAS_TraceClientBBox(start, end, PRESENCE_CROUCH, -1);
		if (!trace.startsolid)
		{
			areanum = AAS_PointAreaNum(trace.endpos);
			VectorCopy(trace.endpos, goalorigin);
			//FIXME: cannot enable next line right now because the reachability
			// does not have to be calculated when the level items are loaded
			//if the origin is in an area with reachability
			//if (AAS_AreaReachability(areanum)) return areanum;
			if (areanum) return areanum;
		} //end if
		else
		{
			//it can very well happen that the AAS_PointAreaNum function tells that
			//a point is in an area and that starting an AAS_TraceClientBBox from that
			//point will return trace.startsolid true
#if 0
			if (AAS_PointAreaNum(start))
			{
				Log_Write("point %f %f %f in area %d but trace startsolid", start[0], start[1], start[2], areanum);
				AAS_DrawPermanentCross(start, 4, LINECOLOR_RED);
			} //end if
			botimport.Print(PRT_MESSAGE, "AAS_BestReachableArea: start solid\n");
#endif
			VectorCopy(start, goalorigin);
			return areanum;
		} //end else
	} //end if
	//
	//AAS_PresenceTypeBoundingBox(PRESENCE_CROUCH, bbmins, bbmaxs);
	//NOTE: the goal origin does not have to be in the goal area
	// because the bot will have to move towards the item origin anyway
	VectorCopy(origin, goalorigin);
	//
	VectorAdd(origin, mins, absmins);
	VectorAdd(origin, maxs, absmaxs);
	//add bounding box size
	//VectorSubtract(absmins, bbmaxs, absmins);
	//VectorSubtract(absmaxs, bbmins, absmaxs);
	//link an invalid (-1) entity
	areas = AAS_LinkEntityClientBBox(absmins, absmaxs, -1, PRESENCE_CROUCH);
	//get the reachable link area
	areanum = AAS_BestReachableLinkArea(areas);
	//unlink the invalid entity
	AAS_UnlinkFromAreas(areas);
	//
	return areanum;
} //end of the function AAS_BestReachableArea
//===========================================================================
// Q2: an item in the middle of a trigger_push that throws a player straight up
// (aerowalk's wind shaft): whoever goes for it is gone before touching it. One
// at the edge of the trigger can be touched by a player who is still outside
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
int AAS_InsidePushPad(vec3_t origin, vec3_t mins, vec3_t maxs, int areanum)
{
	int i, ent, inside;
	vec3_t areastart, absmins, absmaxs, velocity;
	aas_link_t *areas, *link;
	char classname[MAX_EPAIRKEY];

	if (!areanum || !AAS_AreaJumpPad(areanum)) return false;
	//the trigger_push the item is in
	for (ent = AAS_NextBSPEntity(0); ent; ent = AAS_NextBSPEntity(ent))
	{
		if (!AAS_ValueForBSPEpairKey(ent, "classname", classname, MAX_EPAIRKEY)) continue;
		if (strcmp(classname, "trigger_push")) continue;
		if (!AAS_GetJumpPadInfo(ent, areastart, absmins, absmaxs, velocity)) continue;
		for (i = 0; i < 3; i++)
		{
			if (origin[i] + mins[i] > absmaxs[i] || origin[i] + maxs[i] < absmins[i]) break;
		} //end for
		if (i == 3) break;
	} //end for
	//one that throws to the side can throw a player through the item
	if (!ent || VectorLengthSquared(velocity) > 1.1 * velocity[2] * fabs(velocity[2])) return false;
	//a player moves up to 30 units between two frames of the server
	for (i = 0; i < 3; i++)
	{
		absmins[i] = origin[i] + mins[i] - 16;
		absmaxs[i] = origin[i] + maxs[i] + 16;
	} //end for
	areas = AAS_LinkEntityClientBBox(absmins, absmaxs, -1, PRESENCE_NORMAL);
	inside = true;
	for (link = areas; link; link = link->next_area)
	{
		if (AAS_AreaJumpPad(link->areanum)) continue;
		if (AAS_AreaGrounded(link->areanum) || AAS_AreaSwim(link->areanum)) inside = false;
	} //end for
	AAS_UnlinkFromAreas(areas);
	return inside;
} //end of the function AAS_InsidePushPad
//===========================================================================
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
void AAS_SetupReachabilityHeap(void)
{
	int i;

	reachabilityheap = (aas_lreachability_t *) GetClearedMemory(
						AAS_MAX_REACHABILITYSIZE * sizeof(aas_lreachability_t));
	for (i = 0; i < AAS_MAX_REACHABILITYSIZE-1; i++)
	{
		reachabilityheap[i].next = &reachabilityheap[i+1];
	} //end for
	reachabilityheap[AAS_MAX_REACHABILITYSIZE-1].next = NULL;
	nextreachability = reachabilityheap;
	numlreachabilities = 0;
} //end of the function AAS_InitReachabilityHeap
//===========================================================================
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
void AAS_ShutDownReachabilityHeap(void)
{
	FreeMemory(reachabilityheap);
	numlreachabilities = 0;
} //end of the function AAS_ShutDownReachabilityHeap
//===========================================================================
// returns a reachability link
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
aas_lreachability_t *AAS_AllocReachability(void)
{
	aas_lreachability_t *r;

	if (!nextreachability) return NULL;
	//make sure the error message only shows up once
	if (!nextreachability->next) AAS_Error("AAS_MAX_REACHABILITYSIZE\n");
	//
	r = nextreachability;
	nextreachability = nextreachability->next;
	numlreachabilities++;
	return r;
} //end of the function AAS_AllocReachability
//===========================================================================
// frees a reachability link
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
void AAS_FreeReachability(aas_lreachability_t *lreach)
{
	Com_Memset(lreach, 0, sizeof(aas_lreachability_t));

	lreach->next = nextreachability;
	nextreachability = lreach;
	numlreachabilities--;
} //end of the function AAS_FreeReachability
//===========================================================================
// returns true if the area has reachability links
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
int AAS_AreaReachability(int areanum)
{
	if (areanum < 0 || areanum >= aasworld.numareas)
	{
		AAS_Error("AAS_AreaReachability: areanum %d out of range\n", areanum);
		return 0;
	} //end if
	return aasworld.areasettings[areanum].numreachableareas;
} //end of the function AAS_AreaReachability
//===========================================================================
// returns the surface area of all ground faces together of the area
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
float AAS_AreaGroundFaceArea(int areanum)
{
	int i;
	float total;
	aas_area_t *area;
	aas_face_t *face;

	total = 0;
	area = &aasworld.areas[areanum];
	for (i = 0; i < area->numfaces; i++)
	{
		face = &aasworld.faces[abs(aasworld.faceindex[area->firstface + i])];
		if (!(face->faceflags & FACE_GROUND)) continue;
		//
		total += AAS_FaceArea(face);
	} //end for
	return total;
} //end of the function AAS_AreaGroundFaceArea
//===========================================================================
// returns the center of a face
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
void AAS_FaceCenter(int facenum, vec3_t center)
{
	int i;
	float scale;
	aas_face_t *face;
	aas_edge_t *edge;

	face = &aasworld.faces[facenum];

	VectorClear(center);
	for (i = 0; i < face->numedges; i++)
	{
		edge = &aasworld.edges[abs(aasworld.edgeindex[face->firstedge + i])];
		VectorAdd(center, aasworld.vertexes[edge->v[0]], center);
		VectorAdd(center, aasworld.vertexes[edge->v[1]], center);
	} //end for
	scale = 0.5 / face->numedges;
	VectorScale(center, scale, center);
} //end of the function AAS_FaceCenter
//===========================================================================
// returns the maximum distance a player can fall before being damaged
// damage = deltavelocity*deltavelocity  * 0.0001
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
int AAS_FallDamageDistance(void)
{
	float maxzvelocity, gravity, t;

	maxzvelocity = sqrt(30 * 10000);
	gravity = aassettings.phys_gravity;
	t = maxzvelocity / gravity;
	return 0.5 * gravity * t * t;
} //end of the function AAS_FallDamageDistance
//===========================================================================
// distance = 0.5 * gravity * t * t
// vel = t * gravity
// damage = vel * vel * 0.0001
//
// Parameter:			-
// Returns:				-
// Changes Globals:		-
//===========================================================================
float AAS_FallDelta(float distance)
{
	float t, delta, gravity;

	gravity = aassettings.phys_gravity;
	t = sqrt(fabs(distance) * 2 / gravity);
	delta = t * gravity;
	return delta * delta * 0.0001;
} //end of the function AAS_FallDelta
//===========================================================================
// Q2: true if nobody survives the fall.  P_FallingDamage takes (delta - 30) / 2
// health, where Quake III never takes more than 10
//
// Parameter:			areanum		: area the fall ends in
// Returns:				-
// Changes Globals:		-
//===========================================================================
static int AAS_DeadlyFall(int areanum, float distance)
{
	if (AAS_AreaSwim(areanum) || AAS_AreaJumpPad(areanum) || AAS_AreaTeleporter(areanum)) return false;
	return (AAS_FallDelta(distance) - 30) / 2 >= 100;
} //end of the function AAS_DeadlyFall
//===========================================================================
// Q2: the time a bot may lose on a way around a fall.  Quake III adds
// rs_falldamage10 for one that costs 10 health, which is the most there is.
// P_FallingDamage takes (delta - 30) / 2, so a bot without a scratch can be
// down to its last health after one, and one after a fight is dead
//
// Parameter:			falldelta	: as AAS_FallDelta has it
// Returns:				-
// Changes Globals:		-
//===========================================================================
static int AAS_FallTime(float falldelta)
{
	float damage;

	if (falldelta <= aassettings.phys_falldelta5) return 0;
	damage = (falldelta - 30) / 2;
	if (damage > 100) damage = 100;
	return damage * aassettings.rs_falldamage10 / 10;
} //end of the function AAS_FallTime
//===========================================================================
// Q2: the same for the way down a ladder.  Bots do not climb down from the
// floor at its top, they walk over the edge, and longfall has ladders of 1800
// units.
// A bot that walked over it comes down some way off the ladder: q2ctf1's shafts
// end in water, with a rim around it that is dry at the foot of the ladder
//
// Parameter:			origin		: next to the ladder
//						normal		: of the ladder
//						height		: of the floor at the top
// Returns:				-1 if nobody survives it
// Changes Globals:		-
//===========================================================================
static int AAS_LadderFallTime(vec3_t origin, vec3_t normal, float height)
{
	int areanum;
	vec3_t start, end;
	aas_trace_t trace;

	VectorMA(origin, LADDER_FALLDIST, normal, end);
	trace = AAS_TraceClientBBox(origin, end, PRESENCE_CROUCH, -1);
	if (trace.startsolid) return 0;
	VectorCopy(trace.endpos, start);
	VectorCopy(start, end);
	end[2] -= 8192;
	trace = AAS_TraceClientBBox(start, end, PRESENCE_CROUCH, -1);
	if (trace.startsolid) return 0;
	areanum = AAS_PointAreaNum(trace.endpos);
	if (AAS_DeadlyFall(areanum, height - trace.endpos[2])) return -1;
	if (AAS_AreaSwim(areanum) || AAS_AreaJumpPad(areanum) || AAS_AreaTeleporter(areanum)) return 0;
	return AAS_FallTime(AAS_FallDelta(height - trace.endpos[2]));
} //end of the function AAS_LadderFallTime
//===========================================================================
//
// Parameter:			-
// Returns:				-
// Changes Globals:		-
//===========================================================================
float AAS_MaxJumpHeight(float phys_jumpvel)
{
	float phys_gravity;

	phys_gravity = aassettings.phys_gravity;
	//maximum height a player can jump with the given initial z velocity
	return 0.5 * phys_gravity * (phys_jumpvel / phys_gravity) * (phys_jumpvel / phys_gravity);
} //end of the function MaxJumpHeight
//===========================================================================
// returns true if a player can only crouch in the area
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
float AAS_MaxJumpDistance(float phys_jumpvel)
{
	float phys_gravity, phys_maxvelocity, t;

	phys_gravity = aassettings.phys_gravity;
	phys_maxvelocity = aassettings.phys_maxvelocity;
	//time a player takes to fall the height
	t = sqrt(aassettings.rs_maxjumpfallheight / (0.5 * phys_gravity));
   //maximum distance
	return phys_maxvelocity * (t + phys_jumpvel / phys_gravity);
} //end of the function AAS_MaxJumpDistance
//===========================================================================
// returns true if a player can only crouch in the area
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
int AAS_AreaCrouch(int areanum)
{
	if (!(aasworld.areasettings[areanum].presencetype & PRESENCE_NORMAL)) return true;
	else return false;
} //end of the function AAS_AreaCrouch
//===========================================================================
// returns true if it is possible to swim in the area
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
int AAS_AreaSwim(int areanum)
{
	if (aasworld.areasettings[areanum].areaflags & AREA_LIQUID) return true;
	else return false;
} //end of the function AAS_AreaSwim
//===========================================================================
// returns true if the area contains a liquid
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
int AAS_AreaLiquid(int areanum)
{
	if (aasworld.areasettings[areanum].areaflags & AREA_LIQUID) return true;
	else return false;
} //end of the function AAS_AreaLiquid
//===========================================================================
//
// Parameter:			-
// Returns:				-
// Changes Globals:		-
//===========================================================================
int AAS_AreaLava(int areanum)
{
	return (aasworld.areasettings[areanum].contents & AREACONTENTS_LAVA);
} //end of the function AAS_AreaLava
//===========================================================================
//
// Parameter:			-
// Returns:				-
// Changes Globals:		-
//===========================================================================
int AAS_AreaSlime(int areanum)
{
	return (aasworld.areasettings[areanum].contents & AREACONTENTS_SLIME);
} //end of the function AAS_AreaSlime
//===========================================================================
// returns true if the area contains ground faces
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
int AAS_AreaGrounded(int areanum)
{
	return (aasworld.areasettings[areanum].areaflags & AREA_GROUNDED);
} //end of the function AAS_AreaGround
//===========================================================================
// returns true if the area contains ladder faces
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
int AAS_AreaLadder(int areanum)
{
	return (aasworld.areasettings[areanum].areaflags & AREA_LADDER);
} //end of the function AAS_AreaLadder
//===========================================================================
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
int AAS_AreaJumpPad(int areanum)
{
	return (aasworld.areasettings[areanum].contents & AREACONTENTS_JUMPPAD);
} //end of the function AAS_AreaJumpPad
//===========================================================================
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
int AAS_AreaTeleporter(int areanum)
{
	return (aasworld.areasettings[areanum].contents & AREACONTENTS_TELEPORTER);
} //end of the function AAS_AreaTeleporter
//===========================================================================
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
int AAS_AreaClusterPortal(int areanum)
{
	return (aasworld.areasettings[areanum].contents & AREACONTENTS_CLUSTERPORTAL);
} //end of the function AAS_AreaClusterPortal
//===========================================================================
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
int AAS_AreaDoNotEnter(int areanum)
{
	return (aasworld.areasettings[areanum].contents & AREACONTENTS_DONOTENTER);
} //end of the function AAS_AreaDoNotEnter
//===========================================================================
// returns the time it takes perform a barrier jump
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
unsigned short int AAS_BarrierJumpTravelTime(void)
{
	return aassettings.phys_jumpvel / (aassettings.phys_gravity * 0.1);
} //end op the function AAS_BarrierJumpTravelTime
//===========================================================================
// returns true if there already exists a reachability from area1 to area2
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
qboolean AAS_ReachabilityExists(int area1num, int area2num)
{
	aas_lreachability_t *r;

	for (r = areareachability[area1num]; r; r = r->next)
	{
		if (r->areanum == area2num) return true;
	} //end for
	return false;
} //end of the function AAS_ReachabilityExists
//===========================================================================
// returns true if there is a solid just after the end point when going
// from start to end
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
int AAS_NearbySolidOrGap(vec3_t start, vec3_t end)
{
	vec3_t dir, testpoint;
	int areanum;

	VectorSubtract(end, start, dir);
	dir[2] = 0;
	VectorNormalize(dir);
	VectorMA(end, 48, dir, testpoint);

	areanum = AAS_PointAreaNum(testpoint);
	if (!areanum)
	{
		testpoint[2] += 16;
		areanum = AAS_PointAreaNum(testpoint);
		if (!areanum) return true;
	} //end if
	VectorMA(end, 64, dir, testpoint);
	areanum = AAS_PointAreaNum(testpoint);
	if (areanum)
	{
		if (!AAS_AreaSwim(areanum) && !AAS_AreaGrounded(areanum)) return true;
	} //end if
	return false;
} //end of the function AAS_SolidGapTime
//===========================================================================
// searches for swim reachabilities between adjacent areas
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
int AAS_Reachability_Swim(int area1num, int area2num)
{
	int i, j, face1num, face2num, side1;
	aas_area_t *area1, *area2;
	aas_lreachability_t *lreach;
	aas_face_t *face1;
	aas_plane_t *plane;
	vec3_t start;

	if (!AAS_AreaSwim(area1num) || !AAS_AreaSwim(area2num)) return false;
	//if the second area is crouch only
	if (!(aasworld.areasettings[area2num].presencetype & PRESENCE_NORMAL)) return false;

	area1 = &aasworld.areas[area1num];
	area2 = &aasworld.areas[area2num];

	//if the areas are not near enough
	for (i = 0; i < 3; i++)
	{
		if (area1->mins[i] > area2->maxs[i] + 10) return false;
		if (area1->maxs[i] < area2->mins[i] - 10) return false;
	} //end for
	//find a shared face and create a reachability link
	for (i = 0; i < area1->numfaces; i++)
	{
		face1num = aasworld.faceindex[area1->firstface + i];
		side1 = face1num < 0;
		face1num = abs(face1num);
		//
		for (j = 0; j < area2->numfaces; j++)
		{
			face2num = abs(aasworld.faceindex[area2->firstface + j]);
			//
			if (face1num == face2num)
			{
				AAS_FaceCenter(face1num, start);
				//
				if (AAS_PointContents(start) & (CONTENTS_LAVA|CONTENTS_SLIME|CONTENTS_WATER))
				{
					//
					face1 = &aasworld.faces[face1num];
					//create a new reachability link
					lreach = AAS_AllocReachability();
					if (!lreach) return false;
					lreach->areanum = area2num;
					lreach->facenum = face1num;
					lreach->edgenum = 0;
					VectorCopy(start, lreach->start);
					plane = &aasworld.planes[face1->planenum ^ side1];
					VectorMA(lreach->start, -INSIDEUNITS, plane->normal, lreach->end);
					lreach->traveltype = TRAVEL_SWIM;
					lreach->traveltime = 1;
					//if the volume of the area is rather small
					if (AAS_AreaVolume(area2num) < 800)
						lreach->traveltime += 200;
					//if (!(AAS_PointContents(start) & MASK_WATER)) lreach->traveltime += 500;
					//link the reachability
					lreach->next = areareachability[area1num];
					areareachability[area1num] = lreach;
					reach_swim++;
					return true;
				} //end if
			} //end if
		} //end for
	} //end for
	return false;
} //end of the function AAS_Reachability_Swim
//===========================================================================
// the height of an area's floor at a horizontal position: the area is convex,
// so that is the highest of its ground faces' planes there
//
// Parameter:				-
// Returns:					false if the area has no ground
// Changes Globals:		-
//===========================================================================
static int AAS_AreaFloorHeight(int areanum, vec3_t point, float *height)
{
	int i, found;
	float z;
	aas_area_t *area;
	aas_face_t *face;
	aas_plane_t *plane;

	found = false;
	area = &aasworld.areas[areanum];
	for (i = 0; i < area->numfaces; i++)
	{
		face = &aasworld.faces[abs(aasworld.faceindex[area->firstface + i])];
		if (!(face->faceflags & FACE_GROUND)) continue;
		plane = &aasworld.planes[face->planenum];
		if (fabs(plane->normal[2]) < 0.1) continue;
		z = (plane->dist - plane->normal[0] * point[0] - plane->normal[1] * point[1]) / plane->normal[2];
		if (!found || z > *height) *height = z;
		found = true;
	} //end for
	return found;
} //end of the function AAS_AreaFloorHeight
//===========================================================================
// the area a player is in who stands at the given point
//
// Parameter:				point	: where he stands
//							height	: of the floor next to there
// Returns:					-
// Changes Globals:		-
//===========================================================================
static int AAS_StandingAreaNum(vec3_t point, float height)
{
	vec3_t start, end;
	aas_trace_t trace;

	//a slope as steep as one can stand on rises as fast as it goes forward
	VectorCopy(point, start);
	start[2] = height + INSIDEUNITS_WALKEND + 2;
	VectorCopy(point, end);
	end[2] = height - INSIDEUNITS_WALKEND - 2;
	trace = AAS_TraceClientBBox(start, end, PRESENCE_CROUCH, -1);
	if (trace.startsolid || trace.fraction >= 1) return 0;
	trace.endpos[2] += 0.125;
	return AAS_PointAreaNum(trace.endpos);
} //end of the function AAS_StandingAreaNum
//===========================================================================
// Face-adjacent walk reachability: when the edge-based algorithms all fail
// (common with Q2 BSP where ground face edges at area boundaries may not
// be shared or coplanar), use direct AAS face adjacency.  Every AAS face
// stores frontarea/backarea — if two grounded areas share a face and their
// floors are at similar heights where they touch, a walk reachability must
// exist.
//
// Parameter:				-
// Returns:					true if a walk reachability was created
// Changes Globals:		-
//===========================================================================
int AAS_Reachability_WalkFaceAdjacent(int area1num, int area2num)
{
	int i, j, k, edgenum, faceidx, bestfaceidx;
	float zdiff, z1, z2, dist, cost, bestcost;
	float *v1, *v2;
	vec3_t end1, end2, point, spot, start, end, dir;
	aas_area_t *a1, *a2;
	aas_face_t *face;
	aas_lreachability_t *lreach;
	//the middle of the shared face first
	static const float fractions[] = {0.5, 0.4, 0.6, 0.3, 0.7, 0.2, 0.8, 0.1, 0.9};

	if (!AAS_AreaGrounded(area1num) || !AAS_AreaGrounded(area2num)) return false;

	a1 = &aasworld.areas[area1num];
	a2 = &aasworld.areas[area2num];

	//horizontal direction from area1 center to area2 center
	VectorSubtract(a2->center, a1->center, dir);
	dir[2] = 0;
	if (VectorNormalize(dir) < 0.1f) return false;

	//find the spot on a shared face where the floors are closest, and of those
	//that differ by less than 4 units the one closest to the middle: next to the
	//end of the face can be a wall.  Neither center[2] nor mins[2] can tell: a
	//tall ceiling moves the one, and the other is the lowest point of a floor
	//that slopes.  Next to a ramp both gave links through its side, up to a floor
	//out of reach.  Down more than a step the middle is best as well: towards an
	//end there can be next to no floor to land on, as on border's deck.
	//Whoever goes there has to get out of area1.  From a sliver of a slope to the
	//floor below it the line between the centers can run along the face: on q2ctf4
	//bots with the flag walked to and fro on such a link for half a minute
	bestfaceidx = 0;
	bestcost = 0;
	zdiff = 0;
	VectorClear(start); //make compiler happy
	VectorClear(end);
	for (i = 0; i < 2 * a1->numfaces; i++)
	{
		//if there is no such spot once more, straight through the faces
		if (i == a1->numfaces && bestfaceidx) break;
		faceidx = aasworld.faceindex[a1->firstface + i % a1->numfaces];
		face = &aasworld.faces[abs(faceidx)];
		//positive faceindex: normal points into this area, backarea is the neighbor
		//negative faceindex: normal points away, frontarea is the neighbor
		if (faceidx > 0) { if (face->backarea != area2num) continue; }
		else             { if (face->frontarea != area2num) continue; }
		if (i >= a1->numfaces)
		{
			VectorScale(aasworld.planes[face->planenum].normal, faceidx > 0 ? -1 : 1, dir);
			dir[2] = 0;
			if (VectorNormalize(dir) < 0.1f) continue;
		} //end if

		//the two vertexes with the largest horizontal distance
		dist = -1;
		for (j = 0; j < face->numedges; j++)
		{
			edgenum = aasworld.edgeindex[face->firstedge + j];
			v1 = aasworld.vertexes[aasworld.edges[abs(edgenum)].v[edgenum < 0]];
			for (k = 0; k < j; k++)
			{
				edgenum = aasworld.edgeindex[face->firstedge + k];
				v2 = aasworld.vertexes[aasworld.edges[abs(edgenum)].v[edgenum < 0]];
				if (Square(v1[0] - v2[0]) + Square(v1[1] - v2[1]) <= dist) continue;
				dist = Square(v1[0] - v2[0]) + Square(v1[1] - v2[1]);
				VectorCopy(v1, end1);
				VectorCopy(v2, end2);
			} //end for
		} //end for
		if (dist < 0) continue;

		for (j = 0; j < ARRAY_LEN(fractions); j++)
		{
			VectorSubtract(end2, end1, point);
			VectorMA(end1, fractions[j], point, point);
			if (!AAS_AreaFloorHeight(area1num, point, &z1)) continue;
			if (!AAS_AreaFloorHeight(area2num, point, &z2)) continue;
			cost = z2 - z1 < -aassettings.phys_maxstep ? aassettings.phys_maxstep : fabs(z2 - z1);
			cost = floor(cost / 4) * ARRAY_LEN(fractions) + j;
			if (bestfaceidx && cost >= bestcost) continue;
			VectorMA(point, INSIDEUNITS_WALKEND, dir, spot);
			if (AAS_StandingAreaNum(spot, z2) == area1num) continue;
			bestfaceidx = faceidx;
			bestcost = cost;
			zdiff = z2 - z1; //positive = area2 higher
			//start inside area1, end inside area2
			VectorMA(point, -INSIDEUNITS_WALKEND, dir, start);
			VectorCopy(spot, end);
			start[2] = z1 + 1;
			end[2]   = z2 + 1;
		} //end for
	} //end for
	if (!bestfaceidx) return false;

	//determine travel type based on floor height difference
	if (zdiff > -aassettings.phys_maxstep && zdiff < aassettings.phys_maxstep)
	{
		//within step height — walk reachability
		lreach = AAS_AllocReachability();
		if (!lreach) return false;
		lreach->areanum = area2num;
		lreach->facenum = 0;
		lreach->edgenum = abs(bestfaceidx);
		VectorCopy(start, lreach->start);
		VectorCopy(end, lreach->end);
		lreach->traveltype = TRAVEL_WALK;
		lreach->traveltime = 1;
		lreach->next = areareachability[area1num];
		areareachability[area1num] = lreach;
		reach_walk++;
		return true;
	}
	else if (zdiff > 0 && zdiff < aassettings.phys_maxbarrier)
	{
		//area2 higher than step but within barrier height — barrier jump
		if (!AAS_AreaCrouch(area1num) && !AAS_AreaCrouch(area2num))
		{
			lreach = AAS_AllocReachability();
			if (!lreach) return false;
			lreach->areanum = area2num;
			lreach->facenum = 0;
			lreach->edgenum = abs(bestfaceidx);
			VectorCopy(start, lreach->start);
			VectorCopy(end, lreach->end);
			lreach->traveltype = TRAVEL_BARRIERJUMP;
			lreach->traveltime = aassettings.rs_barrierjump;
			lreach->next = areareachability[area1num];
			areareachability[area1num] = lreach;
			reach_barrier++;
			return true;
		}
	}
	else if (zdiff < 0)
	{
		//area2 is lower — walk off ledge
		float falldist = -zdiff;
		if ((!aassettings.rs_maxfallheight || falldist < aassettings.rs_maxfallheight) &&
			!AAS_DeadlyFall(area2num, falldist))
		{
			lreach = AAS_AllocReachability();
			if (!lreach) return false;
			lreach->areanum = area2num;
			lreach->facenum = 0;
			lreach->edgenum = abs(bestfaceidx);
			VectorCopy(start, lreach->start);
			VectorCopy(end, lreach->end);
			lreach->traveltype = TRAVEL_WALKOFFLEDGE;
			lreach->traveltime = aassettings.rs_startwalkoffledge +
				falldist * 50 / aassettings.phys_gravity;
			//fall damage travel time penalties
			if (!AAS_AreaSwim(area2num) && !AAS_AreaJumpPad(area2num))
			{
				lreach->traveltime += AAS_FallTime(AAS_FallDelta(falldist));
			}
			lreach->next = areareachability[area1num];
			areareachability[area1num] = lreach;
			reach_walkoffledge++;
			return true;
		}
	}
	//zdiff > maxbarrier: too high to barrier jump up — no reachability
	//(reverse direction will be handled as walk-off-ledge)
	return false;
} //end of the function AAS_Reachability_WalkFaceAdjacent
//===========================================================================
// searches for reachabilities between adjacent areas with equal floor
// heights
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
int AAS_Reachability_EqualFloorHeight(int area1num, int area2num)
{
	int i, j, edgenum, edgenum1, edgenum2, foundreach, side;
	float height, bestheight, length, bestlength;
	vec3_t dir, start, end, normal, invgravity, gravitydirection = {0, 0, -1};
	vec3_t edgevec;
	aas_area_t *area1, *area2;
	aas_face_t *face1, *face2;
	aas_edge_t *edge;
	aas_plane_t *plane2;
	aas_lreachability_t lr, *lreach;

	if (!AAS_AreaGrounded(area1num) || !AAS_AreaGrounded(area2num)) return false;

	area1 = &aasworld.areas[area1num];
	area2 = &aasworld.areas[area2num];
	//if the areas are not near enough in the x-y direction
	for (i = 0; i < 2; i++)
	{
		if (area1->mins[i] > area2->maxs[i] + 10) return false;
		if (area1->maxs[i] < area2->mins[i] - 10) return false;
	} //end for
	//if area 2 is too high above area 1
	if (area2->mins[2] > area1->maxs[2]) return false;
	//
	VectorCopy(gravitydirection, invgravity);
	VectorInverse(invgravity);
	//
	bestheight = 99999;
	bestlength = 0;
	foundreach = false;
	Com_Memset(&lr, 0, sizeof(aas_lreachability_t)); //make the compiler happy
	//
	//check if the areas have ground faces with a common edge
	//if existing use the lowest common edge for a reachability link
	for (i = 0; i < area1->numfaces; i++)
	{
		face1 = &aasworld.faces[abs(aasworld.faceindex[area1->firstface + i])];
		if (!(face1->faceflags & FACE_GROUND)) continue;
		//
		for (j = 0; j < area2->numfaces; j++)
		{
			face2 = &aasworld.faces[abs(aasworld.faceindex[area2->firstface + j])];
			if (!(face2->faceflags & FACE_GROUND)) continue;
			//if there is a common edge
			for (edgenum1 = 0; edgenum1 < face1->numedges; edgenum1++)
			{
				for (edgenum2 = 0; edgenum2 < face2->numedges; edgenum2++)
				{
					if (abs(aasworld.edgeindex[face1->firstedge + edgenum1]) !=
							abs(aasworld.edgeindex[face2->firstedge + edgenum2]))
									continue;
					edgenum = aasworld.edgeindex[face1->firstedge + edgenum1];
					side = edgenum < 0;
					edge = &aasworld.edges[abs(edgenum)];
					//get the length of the edge
					VectorSubtract(aasworld.vertexes[edge->v[1]],
								aasworld.vertexes[edge->v[0]], dir);
					length = VectorLength(dir);
					//get the start point
					VectorAdd(aasworld.vertexes[edge->v[0]],
								aasworld.vertexes[edge->v[1]], start);
					VectorScale(start, 0.5, start);
					VectorCopy(start, end);
					//get the end point several units inside area2
					//and the start point several units inside area1
					//NOTE: normal is pointing into area2 because the
					//face edges are stored counter clockwise
					VectorSubtract(aasworld.vertexes[edge->v[side]],
								aasworld.vertexes[edge->v[!side]], edgevec);
					plane2 = &aasworld.planes[face2->planenum];
					CrossProduct(edgevec, plane2->normal, normal);
					VectorNormalize(normal);
					//
					//VectorMA(start, -1, normal, start);
					VectorMA(end, INSIDEUNITS_WALKEND, normal, end);
					VectorMA(start, INSIDEUNITS_WALKSTART, normal, start);
					end[2] += 0.125;
					//
					height = DotProduct(invgravity, start);
					//NOTE: if there's nearby solid or a gap area after this area
					//disabled this crap
					//if (AAS_NearbySolidOrGap(start, end)) height += 200;
					//NOTE: disabled because it disables reachabilities to very small areas
					//if (AAS_PointAreaNum(end) != area2num) continue;
					//get the longest lowest edge
					if (height < bestheight ||
							(height < bestheight + 1 && length > bestlength))
					{
						bestheight = height;
						bestlength = length;
						//create a new reachability link
						lr.areanum = area2num;
						lr.facenum = 0;
						lr.edgenum = edgenum;
						VectorCopy(start, lr.start);
						VectorCopy(end, lr.end);
						lr.traveltype = TRAVEL_WALK;
						lr.traveltime = 1;
						foundreach = true;
					} //end if
				} //end for
			} //end for
		} //end for
	} //end for
	if (foundreach)
	{
		//create a new reachability link
		lreach = AAS_AllocReachability();
		if (!lreach) return false;
		lreach->areanum = lr.areanum;
		lreach->facenum = lr.facenum;
		lreach->edgenum = lr.edgenum;
		VectorCopy(lr.start, lreach->start);
		VectorCopy(lr.end, lreach->end);
		lreach->traveltype = lr.traveltype;
		lreach->traveltime = lr.traveltime;
		lreach->next = areareachability[area1num];
		areareachability[area1num] = lreach;
		//if going into a crouch area
		if (!AAS_AreaCrouch(area1num) && AAS_AreaCrouch(area2num))
		{
			lreach->traveltime += aassettings.rs_startcrouch;
		} //end if
		/*
		//NOTE: if there's nearby solid or a gap area after this area
		if (!AAS_NearbySolidOrGap(lreach->start, lreach->end))
		{
			lreach->traveltime += 100;
		} //end if
		*/
		//avoid rather small areas
		//if (AAS_AreaGroundFaceArea(lreach->areanum) < 500) lreach->traveltime += 100;
		//
		reach_equalfloor++;
		return true;
	} //end if
	return false;
} //end of the function AAS_Reachability_EqualFloorHeight
//===========================================================================
// searches step, barrier, waterjump and walk off ledge reachabilities
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
int AAS_Reachability_Step_Barrier_WaterJump_WalkOffLedge(int area1num, int area2num)
{
	int i, j, k, l, edge1num, edge2num, areas[10], numareas;
	int ground_bestarea2groundedgenum, ground_foundreach;
	int water_bestarea2groundedgenum, water_foundreach;
	int side1, area1swim, faceside1, groundface1num;
	float dist, dist1, dist2, diff, ortdot;
	//float invgravitydot;
	float x1, x2, x3, x4, y1, y2, y3, y4, tmp, y;
	float length, ground_bestlength, water_bestlength, ground_bestdist, water_bestdist;
	vec3_t v1, v2, v3, v4, tmpv, p1area1, p1area2, p2area1, p2area2;
	vec3_t normal, ort, edgevec, start, end, dir;
	vec3_t ground_beststart = {0, 0, 0}, ground_bestend = {0, 0, 0}, ground_bestnormal = {0, 0, 0};
	vec3_t water_beststart = {0, 0, 0}, water_bestend = {0, 0, 0}, water_bestnormal = {0, 0, 0};
	vec3_t invgravity = {0, 0, 1};
	vec3_t testpoint;
	aas_plane_t *plane;
	aas_area_t *area1, *area2;
	aas_face_t *groundface1, *groundface2;
	aas_edge_t *edge1, *edge2;
	aas_lreachability_t *lreach;
	aas_trace_t trace;

	//must be able to walk or swim in the first area
	if (!AAS_AreaGrounded(area1num) && !AAS_AreaSwim(area1num)) return false;
	//
	if (!AAS_AreaGrounded(area2num) && !AAS_AreaSwim(area2num)) return false;
	//
	area1 = &aasworld.areas[area1num];
	area2 = &aasworld.areas[area2num];
	//if the first area contains a liquid
	area1swim = AAS_AreaSwim(area1num);
	//if the areas are not near enough in the x-y direction
	for (i = 0; i < 2; i++)
	{
		if (area1->mins[i] > area2->maxs[i] + 10) return false;
		if (area1->maxs[i] < area2->mins[i] - 10) return false;
	} //end for
	//
	ground_foundreach = false;
	ground_bestdist = 99999;
	ground_bestlength = 0;
	ground_bestarea2groundedgenum = 0;
	//
	water_foundreach = false;
	water_bestdist = 99999;
	water_bestlength = 0;
	water_bestarea2groundedgenum = 0;
	//
	for (i = 0; i < area1->numfaces; i++)
	{
		groundface1num = aasworld.faceindex[area1->firstface + i];
		faceside1 = groundface1num < 0;
		groundface1 = &aasworld.faces[abs(groundface1num)];
		//if this isn't a ground face
		if (!(groundface1->faceflags & FACE_GROUND))
		{
			//if we can swim in the first area
			if (area1swim)
			{
				//face plane must be more or less horizontal
				plane = &aasworld.planes[groundface1->planenum ^ (!faceside1)];
				if (DotProduct(plane->normal, invgravity) < 0.7) continue;
			} //end if
			else
			{
				//if we can't swim in the area it must be a ground face
				continue;
			} //end else
		} //end if
		//
		for (k = 0; k < groundface1->numedges; k++)
		{
			edge1num = aasworld.edgeindex[groundface1->firstedge + k];
			side1 = (edge1num < 0);
			//NOTE: for water faces we must take the side area 1 is
			// on into account because the face is shared and doesn't
			// have to be oriented correctly
			if (!(groundface1->faceflags & FACE_GROUND)) side1 = (side1 == faceside1);
			edge1num = abs(edge1num);
			edge1 = &aasworld.edges[edge1num];
			//vertexes of the edge
			VectorCopy(aasworld.vertexes[edge1->v[!side1]], v1);
			VectorCopy(aasworld.vertexes[edge1->v[side1]], v2);
			//get a vertical plane through the edge
			//NOTE: normal is pointing into area 2 because the
			//face edges are stored counter clockwise
			VectorSubtract(v2, v1, edgevec);
			CrossProduct(edgevec, invgravity, normal);
			VectorNormalize(normal);
			dist = DotProduct(normal, v1);
			//check the faces from the second area
			for (j = 0; j < area2->numfaces; j++)
			{
				groundface2 = &aasworld.faces[abs(aasworld.faceindex[area2->firstface + j])];
				//must be a ground face
				if (!(groundface2->faceflags & FACE_GROUND)) continue;
				//check the edges of this ground face
				for (l = 0; l < groundface2->numedges; l++)
				{
					edge2num = abs(aasworld.edgeindex[groundface2->firstedge + l]);
					edge2 = &aasworld.edges[edge2num];
					//vertexes of the edge
					VectorCopy(aasworld.vertexes[edge2->v[0]], v3);
					VectorCopy(aasworld.vertexes[edge2->v[1]], v4);
					//check the distance between the two points and the vertical plane
					//through the edge of area1
					//NOTE: Q3's original tolerance was 0.1, but Q2 BSP uses integer
					//vertex coords and brush expansion with the wider Q2 player bbox
					//can shift ground edges beyond that at area boundaries.
					diff = DotProduct(normal, v3) - dist;
					if (diff < -0.5 || diff > 0.5) continue;
					diff = DotProduct(normal, v4) - dist;
					if (diff < -0.5 || diff > 0.5) continue;
					//
					//project the two ground edges into the step side plane
					//and calculate the shortest distance between the two
					//edges if they overlap in the direction orthogonal to
					//the gravity direction
					CrossProduct(invgravity, normal, ort);
					//invgravitydot = DotProduct(invgravity, invgravity);
					ortdot = DotProduct(ort, ort);
					//projection into the step plane
					//NOTE: since gravity is vertical this is just the z coordinate
					y1 = v1[2];//DotProduct(v1, invgravity) / invgravitydot;
					y2 = v2[2];//DotProduct(v2, invgravity) / invgravitydot;
					y3 = v3[2];//DotProduct(v3, invgravity) / invgravitydot;
					y4 = v4[2];//DotProduct(v4, invgravity) / invgravitydot;
					//
					x1 = DotProduct(v1, ort) / ortdot;
					x2 = DotProduct(v2, ort) / ortdot;
					x3 = DotProduct(v3, ort) / ortdot;
					x4 = DotProduct(v4, ort) / ortdot;
					//
					if (x1 > x2)
					{
						tmp = x1; x1 = x2; x2 = tmp;
						tmp = y1; y1 = y2; y2 = tmp;
						VectorCopy(v1, tmpv); VectorCopy(v2, v1); VectorCopy(tmpv, v2);
					} //end if
					if (x3 > x4)
					{
						tmp = x3; x3 = x4; x4 = tmp;
						tmp = y3; y3 = y4; y4 = tmp;
						VectorCopy(v3, tmpv); VectorCopy(v4, v3); VectorCopy(tmpv, v4);
					} //end if
					//if the two projected edge lines have no overlap
					if (x2 <= x3 || x4 <= x1)
					{
//						Log_Write("lines no overlap: from area %d to %d\r\n", area1num, area2num);
						continue;
					} //end if
					//if the two lines fully overlap
					if ((x1 - 0.5 < x3 && x4 < x2 + 0.5) &&
							(x3 - 0.5 < x1 && x2 < x4 + 0.5))
					{
						dist1 = y3 - y1;
						dist2 = y4 - y2;
						VectorCopy(v1, p1area1);
						VectorCopy(v2, p2area1);
						VectorCopy(v3, p1area2);
						VectorCopy(v4, p2area2);
					} //end if
					else
					{
						//if the points are equal
						if (x1 > x3 - 0.1 && x1 < x3 + 0.1)
						{
							dist1 = y3 - y1;
							VectorCopy(v1, p1area1);
							VectorCopy(v3, p1area2);
						} //end if
						else if (x1 < x3)
						{
							y = y1 + (x3 - x1) * (y2 - y1) / (x2 - x1);
							dist1 = y3 - y;
							VectorCopy(v3, p1area1);
							p1area1[2] = y;
							VectorCopy(v3, p1area2);
						} //end if
						else
						{
							y = y3 + (x1 - x3) * (y4 - y3) / (x4 - x3);
							dist1 = y - y1;
							VectorCopy(v1, p1area1);
							VectorCopy(v1, p1area2);
							p1area2[2] = y;
						} //end if
						//if the points are equal
						if (x2 > x4 - 0.1 && x2 < x4 + 0.1)
						{
							dist2 = y4 - y2;
							VectorCopy(v2, p2area1);
							VectorCopy(v4, p2area2);
						} //end if
						else if (x2 < x4)
						{
							y = y3 + (x2 - x3) * (y4 - y3) / (x4 - x3);
							dist2 = y - y2;
							VectorCopy(v2, p2area1);
							VectorCopy(v2, p2area2);
							p2area2[2] = y;
						} //end if
						else
						{
							y = y1 + (x4 - x1) * (y2 - y1) / (x2 - x1);
							dist2 = y4 - y;
							VectorCopy(v4, p2area1);
							p2area1[2] = y;
							VectorCopy(v4, p2area2);
						} //end else
					} //end else
					//if both distances are pretty much equal
					//then we take the middle of the points
					if (dist1 > dist2 - 1 && dist1 < dist2 + 1)
					{
						dist = dist1;
						VectorAdd(p1area1, p2area1, start);
						VectorScale(start, 0.5, start);
						VectorAdd(p1area2, p2area2, end);
						VectorScale(end, 0.5, end);
					} //end if
					else if (dist1 < dist2)
					{
						dist = dist1;
						VectorCopy(p1area1, start);
						VectorCopy(p1area2, end);
					} //end else if
					else
					{
						dist = dist2;
						VectorCopy(p2area1, start);
						VectorCopy(p2area2, end);
					} //end else
					//get the length of the overlapping part of the edges of the two areas
					VectorSubtract(p2area2, p1area2, dir);
					length = VectorLength(dir);
					//
					if (groundface1->faceflags & FACE_GROUND)
					{
						//if the vertical distance is smaller
						if (dist < ground_bestdist ||
								//or the vertical distance is pretty much the same
								//but the overlapping part of the edges is longer
								(dist < ground_bestdist + 1 && length > ground_bestlength))
						{
							ground_bestdist = dist;
							ground_bestlength = length;
							ground_foundreach = true;
							ground_bestarea2groundedgenum = edge1num;
							//best point towards area1
							VectorCopy(start, ground_beststart);
							//normal is pointing into area2
							VectorCopy(normal, ground_bestnormal);
							//best point towards area2
							VectorCopy(end, ground_bestend);
						} //end if
					} //end if
					else
					{
						//if the vertical distance is smaller
						if (dist < water_bestdist ||
								//or the vertical distance is pretty much the same
								//but the overlapping part of the edges is longer
								(dist < water_bestdist + 1 && length > water_bestlength))
						{
							water_bestdist = dist;
							water_bestlength = length;
							water_foundreach = true;
							water_bestarea2groundedgenum = edge1num;
							//best point towards area1
							VectorCopy(start, water_beststart);
							//normal is pointing into area2
							VectorCopy(normal, water_bestnormal);
							//best point towards area2
							VectorCopy(end, water_bestend);
						} //end if
					} //end else
				} //end for
			} //end for
		} //end for
	} //end for
	//
	// NOTE: swim reachabilities are already filtered out
	//
	// Steps
	//
	//        ---------
	//        |          step height -> TRAVEL_WALK
	//--------|
	//
	//        ---------
	//~~~~~~~~|          step height and low water -> TRAVEL_WALK
	//--------|
	//
	//~~~~~~~~~~~~~~~~~~
	//        ---------
	//        |          step height and low water up to the step -> TRAVEL_WALK
	//--------|
	//
	//check for a step reachability
	if (ground_foundreach)
	{
		//if area2 is higher but lower than the maximum step height
		//NOTE: ground_bestdist >= 0 also catches equal floor reachabilities
		if (ground_bestdist >= 0 && ground_bestdist < aassettings.phys_maxstep)
		{
			//create walk reachability from area1 to area2
			lreach = AAS_AllocReachability();
			if (!lreach) return false;
			lreach->areanum = area2num;
			lreach->facenum = 0;
			lreach->edgenum = ground_bestarea2groundedgenum;
			VectorMA(ground_beststart, INSIDEUNITS_WALKSTART, ground_bestnormal, lreach->start);
			VectorMA(ground_bestend, INSIDEUNITS_WALKEND, ground_bestnormal, lreach->end);
			lreach->traveltype = TRAVEL_WALK;
			lreach->traveltime = 0;//1;
			//if going into a crouch area
			if (!AAS_AreaCrouch(area1num) && AAS_AreaCrouch(area2num))
			{
				lreach->traveltime += aassettings.rs_startcrouch;
			} //end if
			lreach->next = areareachability[area1num];
			areareachability[area1num] = lreach;
			//NOTE: if there's nearby solid or a gap area after this area
			/*
			if (!AAS_NearbySolidOrGap(lreach->start, lreach->end))
			{
				lreach->traveltime += 100;
			} //end if
			*/
			//avoid rather small areas
			//if (AAS_AreaGroundFaceArea(lreach->areanum) < 500) lreach->traveltime += 100;
			//
			reach_step++;
			return true;
		} //end if
	} //end if
	//
	// Water Jumps
	//
	//        ---------
	//        |
	//~~~~~~~~|
	//        |
	//        |          higher than step height and water up to waterjump height -> TRAVEL_WATERJUMP
	//--------|
	//
	//~~~~~~~~~~~~~~~~~~
	//        ---------
	//        |
	//        |
	//        |
	//        |          higher than step height and low water up to the step -> TRAVEL_WATERJUMP
	//--------|
	//
	//check for a waterjump reachability
	if (water_foundreach)
	{
		//get a test point a little bit towards area1
		VectorMA(water_bestend, -INSIDEUNITS, water_bestnormal, testpoint);
		//go down the maximum waterjump height
		testpoint[2] -= aassettings.phys_maxwaterjump;
		//if there IS water the sv_maxwaterjump height below the bestend point
		if (aasworld.areasettings[AAS_PointAreaNum(testpoint)].areaflags & AREA_LIQUID)
		{
			//don't create ridiculous water jump reachabilities from areas very far below
			//the water surface
			if (water_bestdist < aassettings.phys_maxwaterjump + 24)
			{
				//waterjumping from or towards a crouch only area is not possible in Quake2
				if ((aasworld.areasettings[area1num].presencetype & PRESENCE_NORMAL) &&
						(aasworld.areasettings[area2num].presencetype & PRESENCE_NORMAL))
				{
					//create water jump reachability from area1 to area2
					lreach = AAS_AllocReachability();
					if (!lreach) return false;
					lreach->areanum = area2num;
					lreach->facenum = 0;
					lreach->edgenum = water_bestarea2groundedgenum;
					VectorCopy(water_beststart, lreach->start);
					VectorMA(water_bestend, INSIDEUNITS_WATERJUMP, water_bestnormal, lreach->end);
					lreach->traveltype = TRAVEL_WATERJUMP;
					lreach->traveltime = aassettings.rs_waterjump;
					lreach->next = areareachability[area1num];
					areareachability[area1num] = lreach;
					//we've got another waterjump reachability
					reach_waterjump++;
					return true;
				} //end if
			} //end if
		} //end if
	} //end if
	//
	// Barrier Jumps
	//
	//        ---------
	//        |
	//        |
	//        |
	//        |         higher than step height lower than barrier height -> TRAVEL_BARRIERJUMP
	//--------|
	//
	//        ---------
	//        |
	//        |
	//        |
	//~~~~~~~~|         higher than step height lower than barrier height
	//--------|         and a thin layer of water in the area to jump from -> TRAVEL_BARRIERJUMP
	//
	//check for a barrier jump reachability
	if (ground_foundreach)
	{
		//if area2 is higher but lower than the maximum barrier jump height
		if (ground_bestdist > 0 && ground_bestdist < aassettings.phys_maxbarrier)
		{
			//if no water in area1 or a very thin layer of water on the ground
			if (!water_foundreach || (ground_bestdist - water_bestdist < 16))
			{
				//cannot perform a barrier jump towards or from a crouch area in Quake2
				if (!AAS_AreaCrouch(area1num) && !AAS_AreaCrouch(area2num))
				{
					//create barrier jump reachability from area1 to area2
					lreach = AAS_AllocReachability();
					if (!lreach) return false;
					lreach->areanum = area2num;
					lreach->facenum = 0;
					lreach->edgenum = ground_bestarea2groundedgenum;
					VectorMA(ground_beststart, INSIDEUNITS_WALKSTART, ground_bestnormal, lreach->start);
					VectorMA(ground_bestend, INSIDEUNITS_WALKEND, ground_bestnormal, lreach->end);
					lreach->traveltype = TRAVEL_BARRIERJUMP;
					lreach->traveltime = aassettings.rs_barrierjump;//AAS_BarrierJumpTravelTime();
					lreach->next = areareachability[area1num];
					areareachability[area1num] = lreach;
					//we've got another barrierjump reachability
					reach_barrier++;
					return true;
				} //end if
			} //end if
		} //end if
	} //end if
	//
	// Walk and Walk Off Ledge
	//
	//--------|
	//        |          can walk or step back -> TRAVEL_WALK
	//        ---------
	//
	//--------|
	//        |
	//        |
	//        |
	//        |          cannot walk/step back -> TRAVEL_WALKOFFLEDGE
	//        ---------
	//
	//--------|
	//        |
	//        |~~~~~~~~
	//        |
	//        |          cannot step back but can waterjump back -> TRAVEL_WALKOFFLEDGE
	//        ---------  FIXME: create TRAVEL_WALK reach??
	//
	//check for a walk or walk off ledge reachability
	if (ground_foundreach)
	{
		if (ground_bestdist < 0)
		{
			if (ground_bestdist > -aassettings.phys_maxstep)
			{
				//create walk reachability from area1 to area2
				lreach = AAS_AllocReachability();
				if (!lreach) return false;
				lreach->areanum = area2num;
				lreach->facenum = 0;
				lreach->edgenum = ground_bestarea2groundedgenum;
				VectorMA(ground_beststart, INSIDEUNITS_WALKSTART, ground_bestnormal, lreach->start);
				VectorMA(ground_bestend, INSIDEUNITS_WALKEND, ground_bestnormal, lreach->end);
				lreach->traveltype = TRAVEL_WALK;
				lreach->traveltime = 1;
				lreach->next = areareachability[area1num];
				areareachability[area1num] = lreach;
				//we've got another walk reachability
				reach_walk++;
				return true;
			} //end if
			// if no maximum fall height set or less than the max
			if ((!aassettings.rs_maxfallheight || fabs(ground_bestdist) < aassettings.rs_maxfallheight) &&
				!AAS_DeadlyFall(area2num, ground_bestdist)) {
				//trace a bounding box vertically to check for solids
				VectorMA(ground_bestend, INSIDEUNITS, ground_bestnormal, ground_bestend);
				VectorCopy(ground_bestend, start);
				start[2] = ground_beststart[2];
				VectorCopy(ground_bestend, end);
				end[2] += 4;
				trace = AAS_TraceClientBBox(start, end, PRESENCE_NORMAL, -1);
				//if no solids were found
				if (!trace.startsolid && trace.fraction >= 1.0)
				{
					//the trace end point must be in the goal area
					trace.endpos[2] += 1;
					if (AAS_PointAreaNum(trace.endpos) == area2num)
					{
						//if not going through a cluster portal
						numareas = AAS_TraceAreas(start, end, areas, NULL, ARRAY_LEN(areas));
						for (i = 0; i < numareas; i++)
							if (AAS_AreaClusterPortal(areas[i]) ||
								(AAS_AreaTeleporter(areas[i]) && areas[i] != area2num))
								break;
						if (i >= numareas)
						{
							//create a walk off ledge reachability from area1 to area2
							lreach = AAS_AllocReachability();
							if (!lreach) return false;
							lreach->areanum = area2num;
							lreach->facenum = 0;
							lreach->edgenum = ground_bestarea2groundedgenum;
							VectorCopy(ground_beststart, lreach->start);
							VectorCopy(ground_bestend, lreach->end);
							lreach->traveltype = TRAVEL_WALKOFFLEDGE;
							lreach->traveltime = aassettings.rs_startwalkoffledge + fabs(ground_bestdist) * 50 / aassettings.phys_gravity;
							//if falling from too high and not falling into water
							if (!AAS_AreaSwim(area2num) && !AAS_AreaJumpPad(area2num))
							{
								lreach->traveltime += AAS_FallTime(AAS_FallDelta(ground_bestdist));
							} //end if
							lreach->next = areareachability[area1num];
							areareachability[area1num] = lreach;
							//
							reach_walkoffledge++;
							//NOTE: don't create a weapon (rl, bfg) jump reachability here
							//because it interferes with other reachabilities
							//like the ladder reachability
							return true;
						} //end if
					} //end if
				} //end if
			} //end if
		} //end else
	} //end if
	return false;
} //end of the function AAS_Reachability_Step_Barrier_WaterJump_WalkOffLedge
//===========================================================================
// returns the distance between the two vectors
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
float VectorDistance(vec3_t v1, vec3_t v2)
{
	vec3_t dir;

	VectorSubtract(v2, v1, dir);
	return VectorLength(dir);
} //end of the function VectorDistance
//===========================================================================
// returns true if the first vector is between the last two vectors
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
int VectorBetweenVectors(vec3_t v, vec3_t v1, vec3_t v2)
{
	vec3_t dir1, dir2;

	VectorSubtract(v, v1, dir1);
	VectorSubtract(v, v2, dir2);
	return (DotProduct(dir1, dir2) <= 0);
} //end of the function VectorBetweenVectors
//===========================================================================
// returns the mid point between the two vectors
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
void VectorMiddle(vec3_t v1, vec3_t v2, vec3_t middle)
{
	VectorAdd(v1, v2, middle);
	VectorScale(middle, 0.5, middle);
} //end of the function VectorMiddle
//===========================================================================
// calculate a range of points closest to each other on both edges
//
// Parameter:			beststart1		start of the range of points on edge v1-v2
//						beststart2		end of the range of points  on edge v1-v2
//						bestend1		start of the range of points on edge v3-v4
//						bestend2		end of the range of points  on edge v3-v4
//						bestdist		best distance so far
// Returns:				-
// Changes Globals:		-
//===========================================================================
/*
float AAS_ClosestEdgePoints(vec3_t v1, vec3_t v2, vec3_t v3, vec3_t v4,
							aas_plane_t *plane1, aas_plane_t *plane2,
							vec3_t beststart, vec3_t bestend, float bestdist)
{
	vec3_t dir1, dir2, p1, p2, p3, p4;
	float a1, a2, b1, b2, dist;
	int founddist;

	//edge vectors
	VectorSubtract(v2, v1, dir1);
	VectorSubtract(v4, v3, dir2);
	//get the horizontal directions
	dir1[2] = 0;
	dir2[2] = 0;
	//
	// p1 = point on an edge vector of area2 closest to v1
	// p2 = point on an edge vector of area2 closest to v2
	// p3 = point on an edge vector of area1 closest to v3
	// p4 = point on an edge vector of area1 closest to v4
	//
	if (dir2[0])
	{
		a2 = dir2[1] / dir2[0];
		b2 = v3[1] - a2 * v3[0];
		//point on the edge vector of area2 closest to v1
		p1[0] = (DotProduct(v1, dir2) - (a2 * dir2[0] + b2 * dir2[1])) / dir2[0];
		p1[1] = a2 * p1[0] + b2;
		//point on the edge vector of area2 closest to v2
		p2[0] = (DotProduct(v2, dir2) - (a2 * dir2[0] + b2 * dir2[1])) / dir2[0];
		p2[1] = a2 * p2[0] + b2;
	} //end if
	else
	{
		//point on the edge vector of area2 closest to v1
		p1[0] = v3[0];
		p1[1] = v1[1];
		//point on the edge vector of area2 closest to v2
		p2[0] = v3[0];
		p2[1] = v2[1];
	} //end else
	//
	if (dir1[0])
	{
		//
		a1 = dir1[1] / dir1[0];
		b1 = v1[1] - a1 * v1[0];
		//point on the edge vector of area1 closest to v3
		p3[0] = (DotProduct(v3, dir1) - (a1 * dir1[0] + b1 * dir1[1])) / dir1[0];
		p3[1] = a1 * p3[0] + b1;
		//point on the edge vector of area1 closest to v4
		p4[0] = (DotProduct(v4, dir1) - (a1 * dir1[0] + b1 * dir1[1])) / dir1[0];
		p4[1] = a1 * p4[0] + b1;
	} //end if
	else
	{
		//point on the edge vector of area1 closest to v3
		p3[0] = v1[0];
		p3[1] = v3[1];
		//point on the edge vector of area1 closest to v4
		p4[0] = v1[0];
		p4[1] = v4[1];
	} //end else
	//start with zero z-coordinates
	p1[2] = 0;
	p2[2] = 0;
	p3[2] = 0;
	p4[2] = 0;
	//calculate the z-coordinates from the ground planes
	p1[2] = (plane2->dist - DotProduct(plane2->normal, p1)) / plane2->normal[2];
	p2[2] = (plane2->dist - DotProduct(plane2->normal, p2)) / plane2->normal[2];
	p3[2] = (plane1->dist - DotProduct(plane1->normal, p3)) / plane1->normal[2];
	p4[2] = (plane1->dist - DotProduct(plane1->normal, p4)) / plane1->normal[2];
	//
	founddist = false;
	//
	if (VectorBetweenVectors(p1, v3, v4))
	{
		dist = VectorDistance(v1, p1);
		if (dist > bestdist - 0.5 && dist < bestdist + 0.5)
		{
			VectorMiddle(beststart, v1, beststart);
			VectorMiddle(bestend, p1, bestend);
		} //end if
		else if (dist < bestdist)
		{
			bestdist = dist;
			VectorCopy(v1, beststart);
			VectorCopy(p1, bestend);
		} //end if
		founddist = true;
	} //end if
	if (VectorBetweenVectors(p2, v3, v4))
	{
		dist = VectorDistance(v2, p2);
		if (dist > bestdist - 0.5 && dist < bestdist + 0.5)
		{
			VectorMiddle(beststart, v2, beststart);
			VectorMiddle(bestend, p2, bestend);
		} //end if
		else if (dist < bestdist)
		{
			bestdist = dist;
			VectorCopy(v2, beststart);
			VectorCopy(p2, bestend);
		} //end if
		founddist = true;
	} //end else if
	if (VectorBetweenVectors(p3, v1, v2))
	{
		dist = VectorDistance(v3, p3);
		if (dist > bestdist - 0.5 && dist < bestdist + 0.5)
		{
			VectorMiddle(beststart, p3, beststart);
			VectorMiddle(bestend, v3, bestend);
		} //end if
		else if (dist < bestdist)
		{
			bestdist = dist;
			VectorCopy(p3, beststart);
			VectorCopy(v3, bestend);
		} //end if
		founddist = true;
	} //end else if
	if (VectorBetweenVectors(p4, v1, v2))
	{
		dist = VectorDistance(v4, p4);
		if (dist > bestdist - 0.5 && dist < bestdist + 0.5)
		{
			VectorMiddle(beststart, p4, beststart);
			VectorMiddle(bestend, v4, bestend);
		} //end if
		else if (dist < bestdist)
		{
			bestdist = dist;
			VectorCopy(p4, beststart);
			VectorCopy(v4, bestend);
		} //end if
		founddist = true;
	} //end else if
	//if no shortest distance was found the shortest distance
	//is between one of the vertexes of edge1 and one of edge2
	if (!founddist)
	{
		dist = VectorDistance(v1, v3);
		if (dist < bestdist)
		{
			bestdist = dist;
			VectorCopy(v1, beststart);
			VectorCopy(v3, bestend);
		} //end if
		dist = VectorDistance(v1, v4);
		if (dist < bestdist)
		{
			bestdist = dist;
			VectorCopy(v1, beststart);
			VectorCopy(v4, bestend);
		} //end if
		dist = VectorDistance(v2, v3);
		if (dist < bestdist)
		{
			bestdist = dist;
			VectorCopy(v2, beststart);
			VectorCopy(v3, bestend);
		} //end if
		dist = VectorDistance(v2, v4);
		if (dist < bestdist)
		{
			bestdist = dist;
			VectorCopy(v2, beststart);
			VectorCopy(v4, bestend);
		} //end if
	} //end if
	return bestdist;
} //end of the function AAS_ClosestEdgePoints*/

float AAS_ClosestEdgePoints(vec3_t v1, vec3_t v2, vec3_t v3, vec3_t v4,
							aas_plane_t *plane1, aas_plane_t *plane2,
							vec3_t beststart1, vec3_t bestend1,
							vec3_t beststart2, vec3_t bestend2, float bestdist)
{
	vec3_t dir1, dir2, p1, p2, p3, p4;
	float a1, a2, b1, b2, dist, dist1, dist2;
	int founddist;

	//edge vectors
	VectorSubtract(v2, v1, dir1);
	VectorSubtract(v4, v3, dir2);
	//get the horizontal directions
	dir1[2] = 0;
	dir2[2] = 0;
	//
	// p1 = point on an edge vector of area2 closest to v1
	// p2 = point on an edge vector of area2 closest to v2
	// p3 = point on an edge vector of area1 closest to v3
	// p4 = point on an edge vector of area1 closest to v4
	//
	if (dir2[0])
	{
		a2 = dir2[1] / dir2[0];
		b2 = v3[1] - a2 * v3[0];
		//point on the edge vector of area2 closest to v1
		p1[0] = (DotProduct(v1, dir2) - (a2 * dir2[0] + b2 * dir2[1])) / dir2[0];
		p1[1] = a2 * p1[0] + b2;
		//point on the edge vector of area2 closest to v2
		p2[0] = (DotProduct(v2, dir2) - (a2 * dir2[0] + b2 * dir2[1])) / dir2[0];
		p2[1] = a2 * p2[0] + b2;
	} //end if
	else
	{
		//point on the edge vector of area2 closest to v1
		p1[0] = v3[0];
		p1[1] = v1[1];
		//point on the edge vector of area2 closest to v2
		p2[0] = v3[0];
		p2[1] = v2[1];
	} //end else
	//
	if (dir1[0])
	{
		//
		a1 = dir1[1] / dir1[0];
		b1 = v1[1] - a1 * v1[0];
		//point on the edge vector of area1 closest to v3
		p3[0] = (DotProduct(v3, dir1) - (a1 * dir1[0] + b1 * dir1[1])) / dir1[0];
		p3[1] = a1 * p3[0] + b1;
		//point on the edge vector of area1 closest to v4
		p4[0] = (DotProduct(v4, dir1) - (a1 * dir1[0] + b1 * dir1[1])) / dir1[0];
		p4[1] = a1 * p4[0] + b1;
	} //end if
	else
	{
		//point on the edge vector of area1 closest to v3
		p3[0] = v1[0];
		p3[1] = v3[1];
		//point on the edge vector of area1 closest to v4
		p4[0] = v1[0];
		p4[1] = v4[1];
	} //end else
	//start with zero z-coordinates
	p1[2] = 0;
	p2[2] = 0;
	p3[2] = 0;
	p4[2] = 0;
	//calculate the z-coordinates from the ground planes
	p1[2] = (plane2->dist - DotProduct(plane2->normal, p1)) / plane2->normal[2];
	p2[2] = (plane2->dist - DotProduct(plane2->normal, p2)) / plane2->normal[2];
	p3[2] = (plane1->dist - DotProduct(plane1->normal, p3)) / plane1->normal[2];
	p4[2] = (plane1->dist - DotProduct(plane1->normal, p4)) / plane1->normal[2];
	//
	founddist = false;
	//
	if (VectorBetweenVectors(p1, v3, v4))
	{
		dist = VectorDistance(v1, p1);
		if (dist > bestdist - 0.5 && dist < bestdist + 0.5)
		{
			dist1 = VectorDistance(beststart1, v1);
			dist2 = VectorDistance(beststart2, v1);
			if (dist1 > dist2)
			{
				if (dist1 > VectorDistance(beststart1, beststart2)) VectorCopy(v1, beststart2);
			} //end if
			else
			{
				if (dist2 > VectorDistance(beststart1, beststart2)) VectorCopy(v1, beststart1);
			} //end else
			dist1 = VectorDistance(bestend1, p1);
			dist2 = VectorDistance(bestend2, p1);
			if (dist1 > dist2)
			{
				if (dist1 > VectorDistance(bestend1, bestend2)) VectorCopy(p1, bestend2);
			} //end if
			else
			{
				if (dist2 > VectorDistance(bestend1, bestend2)) VectorCopy(p1, bestend1);
			} //end else
		} //end if
		else if (dist < bestdist)
		{
			bestdist = dist;
			VectorCopy(v1, beststart1);
			VectorCopy(v1, beststart2);
			VectorCopy(p1, bestend1);
			VectorCopy(p1, bestend2);
		} //end if
		founddist = true;
	} //end if
	if (VectorBetweenVectors(p2, v3, v4))
	{
		dist = VectorDistance(v2, p2);
		if (dist > bestdist - 0.5 && dist < bestdist + 0.5)
		{
			dist1 = VectorDistance(beststart1, v2);
			dist2 = VectorDistance(beststart2, v2);
			if (dist1 > dist2)
			{
				if (dist1 > VectorDistance(beststart1, beststart2)) VectorCopy(v2, beststart2);
			} //end if
			else
			{
				if (dist2 > VectorDistance(beststart1, beststart2)) VectorCopy(v2, beststart1);
			} //end else
			dist1 = VectorDistance(bestend1, p2);
			dist2 = VectorDistance(bestend2, p2);
			if (dist1 > dist2)
			{
				if (dist1 > VectorDistance(bestend1, bestend2)) VectorCopy(p2, bestend2);
			} //end if
			else
			{
				if (dist2 > VectorDistance(bestend1, bestend2)) VectorCopy(p2, bestend1);
			} //end else
		} //end if
		else if (dist < bestdist)
		{
			bestdist = dist;
			VectorCopy(v2, beststart1);
			VectorCopy(v2, beststart2);
			VectorCopy(p2, bestend1);
			VectorCopy(p2, bestend2);
		} //end if
		founddist = true;
	} //end else if
	if (VectorBetweenVectors(p3, v1, v2))
	{
		dist = VectorDistance(v3, p3);
		if (dist > bestdist - 0.5 && dist < bestdist + 0.5)
		{
			dist1 = VectorDistance(beststart1, p3);
			dist2 = VectorDistance(beststart2, p3);
			if (dist1 > dist2)
			{
				if (dist1 > VectorDistance(beststart1, beststart2)) VectorCopy(p3, beststart2);
			} //end if
			else
			{
				if (dist2 > VectorDistance(beststart1, beststart2)) VectorCopy(p3, beststart1);
			} //end else
			dist1 = VectorDistance(bestend1, v3);
			dist2 = VectorDistance(bestend2, v3);
			if (dist1 > dist2)
			{
				if (dist1 > VectorDistance(bestend1, bestend2)) VectorCopy(v3, bestend2);
			} //end if
			else
			{
				if (dist2 > VectorDistance(bestend1, bestend2)) VectorCopy(v3, bestend1);
			} //end else
		} //end if
		else if (dist < bestdist)
		{
			bestdist = dist;
			VectorCopy(p3, beststart1);
			VectorCopy(p3, beststart2);
			VectorCopy(v3, bestend1);
			VectorCopy(v3, bestend2);
		} //end if
		founddist = true;
	} //end else if
	if (VectorBetweenVectors(p4, v1, v2))
	{
		dist = VectorDistance(v4, p4);
		if (dist > bestdist - 0.5 && dist < bestdist + 0.5)
		{
			dist1 = VectorDistance(beststart1, p4);
			dist2 = VectorDistance(beststart2, p4);
			if (dist1 > dist2)
			{
				if (dist1 > VectorDistance(beststart1, beststart2)) VectorCopy(p4, beststart2);
			} //end if
			else
			{
				if (dist2 > VectorDistance(beststart1, beststart2)) VectorCopy(p4, beststart1);
			} //end else
			dist1 = VectorDistance(bestend1, v4);
			dist2 = VectorDistance(bestend2, v4);
			if (dist1 > dist2)
			{
				if (dist1 > VectorDistance(bestend1, bestend2)) VectorCopy(v4, bestend2);
			} //end if
			else
			{
				if (dist2 > VectorDistance(bestend1, bestend2)) VectorCopy(v4, bestend1);
			} //end else
		} //end if
		else if (dist < bestdist)
		{
			bestdist = dist;
			VectorCopy(p4, beststart1);
			VectorCopy(p4, beststart2);
			VectorCopy(v4, bestend1);
			VectorCopy(v4, bestend2);
		} //end if
		founddist = true;
	} //end else if
	//if no shortest distance was found the shortest distance
	//is between one of the vertexes of edge1 and one of edge2
	if (!founddist)
	{
		dist = VectorDistance(v1, v3);
		if (dist < bestdist)
		{
			bestdist = dist;
			VectorCopy(v1, beststart1);
			VectorCopy(v1, beststart2);
			VectorCopy(v3, bestend1);
			VectorCopy(v3, bestend2);
		} //end if
		dist = VectorDistance(v1, v4);
		if (dist < bestdist)
		{
			bestdist = dist;
			VectorCopy(v1, beststart1);
			VectorCopy(v1, beststart2);
			VectorCopy(v4, bestend1);
			VectorCopy(v4, bestend2);
		} //end if
		dist = VectorDistance(v2, v3);
		if (dist < bestdist)
		{
			bestdist = dist;
			VectorCopy(v2, beststart1);
			VectorCopy(v2, beststart2);
			VectorCopy(v3, bestend1);
			VectorCopy(v3, bestend2);
		} //end if
		dist = VectorDistance(v2, v4);
		if (dist < bestdist)
		{
			bestdist = dist;
			VectorCopy(v2, beststart1);
			VectorCopy(v2, beststart2);
			VectorCopy(v4, bestend1);
			VectorCopy(v4, bestend2);
		} //end if
	} //end if
	return bestdist;
} //end of the function AAS_ClosestEdgePoints
//===========================================================================
// Q2: true for somebody who stands in lava or slime at the given origin.  It can
// be less deep than the 24 units up to the origin, as in demondm6's trenches
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
static int AAS_FeetInLava(vec3_t origin)
{
	vec3_t feet;

	VectorCopy(origin, feet);
	feet[2] -= 22;
	return (AAS_PointContents(feet) & (CONTENTS_LAVA|CONTENTS_SLIME)) != 0;
} //end of the function AAS_FeetInLava
//===========================================================================
// creates possible jump reachabilities between the areas
//
// The two closest points on the ground of the areas are calculated
// One of the points will be on an edge of a ground face of area1 and
// one on an edge of a ground face of area2.
// If there is a range of closest points the point in the middle of this range
// is selected.
// Between these two points there must be one or more gaps.
// If the gaps exist a potential jump is predicted.
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
int AAS_Reachability_Jump(int area1num, int area2num)
{
	int i, j, k, l, face1num, face2num, edge1num, edge2num, traveltype;
	int stopevent, areas[10], numareas;
	float phys_jumpvel, maxjumpdistance, maxjumpheight, height, bestdist, speed;
	vec_t *v1, *v2, *v3, *v4;
	vec3_t beststart = {0}, beststart2 = {0}, bestend = {0}, bestend2 = {0};
	vec3_t teststart, testend, dir, velocity, cmdmove, up = {0, 0, 1}, sidewards;
	aas_area_t *area1, *area2;
	aas_face_t *face1, *face2;
	aas_edge_t *edge1, *edge2;
	aas_plane_t *plane1, *plane2, *plane;
	aas_trace_t trace;
	aas_clientmove_t move;
	aas_lreachability_t *lreach;

	if (!AAS_AreaGrounded(area1num) || !AAS_AreaGrounded(area2num)) return false;
	//cannot jump from or to a crouch area
	if (AAS_AreaCrouch(area1num) || AAS_AreaCrouch(area2num)) return false;
	//
	area1 = &aasworld.areas[area1num];
	area2 = &aasworld.areas[area2num];
	//
	phys_jumpvel = aassettings.phys_jumpvel;
	//maximum distance a player can jump
	maxjumpdistance = 2 * AAS_MaxJumpDistance(phys_jumpvel);
	//maximum height a player can jump with the given initial z velocity
	maxjumpheight = AAS_MaxJumpHeight(phys_jumpvel);

	//if the areas are not near enough in the x-y direction
	for (i = 0; i < 2; i++)
	{
		if (area1->mins[i] > area2->maxs[i] + maxjumpdistance) return false;
		if (area1->maxs[i] < area2->mins[i] - maxjumpdistance) return false;
	} //end for
	//if area2 is way to high to jump up to
	if (area2->mins[2] > area1->maxs[2] + maxjumpheight) return false;
	//
	bestdist = 999999;
	//
	for (i = 0; i < area1->numfaces; i++)
	{
		face1num = aasworld.faceindex[area1->firstface + i];
		face1 = &aasworld.faces[abs(face1num)];
		//if not a ground face
		if (!(face1->faceflags & FACE_GROUND)) continue;
		//
		for (j = 0; j < area2->numfaces; j++)
		{
			face2num = aasworld.faceindex[area2->firstface + j];
			face2 = &aasworld.faces[abs(face2num)];
			//if not a ground face
			if (!(face2->faceflags & FACE_GROUND)) continue;
			//
			for (k = 0; k < face1->numedges; k++)
			{
				edge1num = abs(aasworld.edgeindex[face1->firstedge + k]);
				edge1 = &aasworld.edges[edge1num];
				for (l = 0; l < face2->numedges; l++)
				{
					edge2num = abs(aasworld.edgeindex[face2->firstedge + l]);
					edge2 = &aasworld.edges[edge2num];
					//calculate the minimum distance between the two edges
					v1 = aasworld.vertexes[edge1->v[0]];
					v2 = aasworld.vertexes[edge1->v[1]];
					v3 = aasworld.vertexes[edge2->v[0]];
					v4 = aasworld.vertexes[edge2->v[1]];
					//get the ground planes
					plane1 = &aasworld.planes[face1->planenum];
					plane2 = &aasworld.planes[face2->planenum];
					//
					bestdist = AAS_ClosestEdgePoints(v1, v2, v3, v4, plane1, plane2,
														beststart, bestend,
														beststart2, bestend2, bestdist);
				} //end for
			} //end for
		} //end for
	} //end for
	VectorMiddle(beststart, beststart2, beststart);
	VectorMiddle(bestend, bestend2, bestend);
	if (bestdist > 4 && bestdist < maxjumpdistance)
	{
//		Log_Write("shortest distance between %d and %d is %f\r\n", area1num, area2num, bestdist);
		// if very close and almost no height difference then the bot can walk
		if (bestdist <= 48 && fabs(beststart[2] - bestend[2]) < 8)
		{
			speed = 400;
			traveltype = TRAVEL_WALKOFFLEDGE;
		} //end if
		else if (AAS_HorizontalVelocityForJump(0, beststart, bestend, &speed))
		{
			//FIXME: why multiply with 1.2???
			speed *= 1.2f;
			traveltype = TRAVEL_WALKOFFLEDGE;
		} //end else if
		else
		{
			//get the horizontal speed for the jump, if it isn't possible to calculate this
			//speed (the jump is not possible) then there's no jump reachability created
			if (!AAS_HorizontalVelocityForJump(phys_jumpvel, beststart, bestend, &speed))
				return false;
			speed *= 1.05f;
			traveltype = TRAVEL_JUMP;
			//
			//NOTE: test if the horizontal distance isn't too small
			VectorSubtract(bestend, beststart, dir);
			dir[2] = 0;
			if (VectorLength(dir) < 10)
				return false;
		} //end if
		//
		VectorSubtract(bestend, beststart, dir);
		VectorNormalize(dir);
		VectorMA(beststart, 1, dir, teststart);
		//
		VectorCopy(teststart, testend);
		testend[2] -= 100;
		trace = AAS_TraceClientBBox(teststart, testend, PRESENCE_NORMAL, -1);
		//
		if (trace.startsolid)
			return false;
		if (trace.fraction < 1)
		{
			plane = &aasworld.planes[trace.planenum];
			// if the bot can stand on the surface
			if (DotProduct(plane->normal, up) >= 0.7)
			{
				// if no lava or slime below
				if (!AAS_FeetInLava(trace.endpos))
				{
					if (teststart[2] - trace.endpos[2] <= aassettings.phys_maxbarrier)
						return false;
				} //end if
			} //end if
		} //end if
		//
		VectorMA(bestend, -1, dir, teststart);
		//
		VectorCopy(teststart, testend);
		testend[2] -= 100;
		trace = AAS_TraceClientBBox(teststart, testend, PRESENCE_NORMAL, -1);
		//
		if (trace.startsolid)
			return false;
		if (trace.fraction < 1)
		{
			plane = &aasworld.planes[trace.planenum];
			// if the bot can stand on the surface
			if (DotProduct(plane->normal, up) >= 0.7)
			{
				// if no lava or slime below
				if (!AAS_FeetInLava(trace.endpos))
				{
					if (teststart[2] - trace.endpos[2] <= aassettings.phys_maxbarrier)
						return false;
				} //end if
			} //end if
		} //end if
		//
		// get command movement
		VectorClear(cmdmove);
		if ((traveltype & TRAVELTYPE_MASK) == TRAVEL_JUMP)
			cmdmove[2] = aassettings.phys_jumpvel;
		else
			cmdmove[2] = 0;
		//
		VectorSubtract(bestend, beststart, dir);
		dir[2] = 0;
		VectorNormalize(dir);
		CrossProduct(dir, up, sidewards);
		//
		stopevent = SE_HITGROUND|SE_ENTERWATER|SE_ENTERSLIME|SE_ENTERLAVA|SE_HITGROUNDDAMAGE|SE_TOUCHTELEPORTER;
		if (!AAS_AreaClusterPortal(area1num) && !AAS_AreaClusterPortal(area2num))
			stopevent |= SE_TOUCHCLUSTERPORTAL;
		//
		for (i = 0; i < 3; i++)
		{
			//
			if (i == 1)
				VectorAdd(testend, sidewards, testend);
			else if (i == 2)
				VectorSubtract(bestend, sidewards, testend);
			else
				VectorCopy(bestend, testend);
			VectorSubtract(testend, beststart, dir);
			dir[2] = 0;
			VectorNormalize(dir);
			VectorScale(dir, speed, velocity);
			//
			AAS_PredictClientMovement(&move, -1, beststart, PRESENCE_NORMAL, true,
										velocity, cmdmove, 3, 30, 0.1f,
										stopevent, 0, false);
			// if prediction time wasn't enough to fully predict the movement
			if (move.frames >= 30)
				return false;
			// don't enter slime or lava and don't fall from too high
			if (move.stopevent & (SE_ENTERSLIME|SE_ENTERLAVA))
				return false;
			// never jump or fall through a cluster portal
			if (move.stopevent & SE_TOUCHCLUSTERPORTAL)
				return false;
			// or through a teleporter to somewhere else
			if ((move.stopevent & SE_TOUCHTELEPORTER) && move.endarea != area2num)
				return false;
			//the end position should be in area2, also test a little bit back
			//because the predicted jump could have rushed through the area
			VectorMA(move.endpos, -64, dir, teststart);
			teststart[2] += 1;
			numareas = AAS_TraceAreas(move.endpos, teststart, areas, NULL, ARRAY_LEN(areas));
			for (j = 0; j < numareas; j++)
			{
				if (areas[j] == area2num)
					break;
			} //end for
			if (j < numareas)
				break;
		}
		if (i >= 3)
			return false;
		//
#ifdef REACH_DEBUG
		//create the reachability
		Log_Write("jump reachability between %d and %d\r\n", area1num, area2num);
#endif //REACH_DEBUG
		//create a new reachability link
		lreach = AAS_AllocReachability();
		if (!lreach) return false;
		lreach->areanum = area2num;
		lreach->facenum = 0;
		lreach->edgenum = 0;
		VectorCopy(beststart, lreach->start);
		VectorCopy(bestend, lreach->end);
		lreach->traveltype = traveltype;

		VectorSubtract(bestend, beststart, dir);
		height = dir[2];
		dir[2] = 0;
		if ((traveltype & TRAVELTYPE_MASK) == TRAVEL_WALKOFFLEDGE && height > VectorLength(dir))
		{
			lreach->traveltime = aassettings.rs_startwalkoffledge + height * 50 / aassettings.phys_gravity;
		}
		else
		{
			lreach->traveltime = aassettings.rs_startjump + VectorDistance(bestend, beststart) * 240 / aassettings.phys_maxwalkvelocity;
		} //end if
		//
		if (!AAS_AreaJumpPad(area2num))
		{
			lreach->traveltime += AAS_FallTime(AAS_FallDelta(beststart[2] - bestend[2]));
		} //end if
		lreach->next = areareachability[area1num];
		areareachability[area1num] = lreach;
		//
		if ((traveltype & TRAVELTYPE_MASK) == TRAVEL_JUMP)
			reach_jump++;
		else
			reach_walkoffledge++;
	} //end if
	return false;
} //end of the function AAS_Reachability_Jump
//===========================================================================
// create a possible ladder reachability from area1 to area2
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
int AAS_Reachability_Ladder(int area1num, int area2num)
{
	int i, j, k, l, edge1num, edge2num, sharededgenum = 0, lowestedgenum = 0;
	int face1num, face2num, ladderface1num = 0, ladderface2num = 0;
	int ladderface1vertical, ladderface2vertical, firstv, falltime;
	float face1area, face2area, bestface1area = -9999, bestface2area = -9999;
	float phys_jumpvel, maxjumpheight;
	vec3_t area1point, area2point, v1, v2, up = {0, 0, 1};
	vec3_t mid, lowestpoint = {0, 0}, start, end, sharededgevec, dir;
	aas_area_t *area1, *area2;
	aas_face_t *face1, *face2, *ladderface1 = NULL, *ladderface2 = NULL;
	aas_plane_t *plane1, *plane2;
	aas_edge_t *sharededge, *edge1;
	aas_lreachability_t *lreach;
	aas_trace_t trace;

	if (!AAS_AreaLadder(area1num) || !AAS_AreaLadder(area2num)) return false;
	//
	phys_jumpvel = aassettings.phys_jumpvel;
	//maximum height a player can jump with the given initial z velocity
	maxjumpheight = AAS_MaxJumpHeight(phys_jumpvel);

	area1 = &aasworld.areas[area1num];
	area2 = &aasworld.areas[area2num];
	
	for (i = 0; i < area1->numfaces; i++)
	{
		face1num = aasworld.faceindex[area1->firstface + i];
		face1 = &aasworld.faces[abs(face1num)];
		//if not a ladder face
		if (!(face1->faceflags & FACE_LADDER)) continue;
		//
		for (j = 0; j < area2->numfaces; j++)
		{
			face2num = aasworld.faceindex[area2->firstface + j];
			face2 = &aasworld.faces[abs(face2num)];
			//if not a ladder face
			if (!(face2->faceflags & FACE_LADDER)) continue;
			//check if the faces share an edge
			for (k = 0; k < face1->numedges; k++)
			{
				edge1num = aasworld.edgeindex[face1->firstedge + k];
				for (l = 0; l < face2->numedges; l++)
				{
					edge2num = aasworld.edgeindex[face2->firstedge + l];
					if (abs(edge1num) == abs(edge2num))
					{
						//get the face with the largest area
						face1area = AAS_FaceArea(face1);
						face2area = AAS_FaceArea(face2);
						if (face1area > bestface1area && face2area > bestface2area)
						{
							bestface1area = face1area;
							bestface2area = face2area;
							ladderface1 = face1;
							ladderface2 = face2;
							ladderface1num = face1num;
							ladderface2num = face2num;
							sharededgenum = edge1num;
						} //end if
						break;
					} //end if
				} //end for
				if (l != face2->numedges) break;
			} //end for
		} //end for
	} //end for
	//
	if (ladderface1 && ladderface2)
	{
		//get the middle of the shared edge
		sharededge = &aasworld.edges[abs(sharededgenum)];
		firstv = sharededgenum < 0;
		//
		VectorCopy(aasworld.vertexes[sharededge->v[firstv]], v1);
		VectorCopy(aasworld.vertexes[sharededge->v[!firstv]], v2);
		VectorAdd(v1, v2, area1point);
		VectorScale(area1point, 0.5, area1point);
		VectorCopy(area1point, area2point);
		//
		//if the face plane in area 1 is pretty much vertical
		plane1 = &aasworld.planes[ladderface1->planenum ^ (ladderface1num < 0)];
		plane2 = &aasworld.planes[ladderface2->planenum ^ (ladderface2num < 0)];
		//
		//get the points really into the areas
		VectorSubtract(v2, v1, sharededgevec);
		CrossProduct(plane1->normal, sharededgevec, dir);
		VectorNormalize(dir);
		//NOTE: 32 because that's larger than 16 (bot bbox x,y)
		VectorMA(area1point, -32, dir, area1point);
		VectorMA(area2point, 32, dir, area2point);
		//
		//Q2: id's tests here were abs() < 0.1, which truncates to an int and
		//so took every ladder face that is not flat for a vertical one, and
		//every shared edge less than a unit high for a flat one. Quake II
		//climbs a ladder at any slope and its maps have sloped ones, which
		//ioquake3's fabsf() < 0.1 cut off from the rest of the map: keep id's.
		ladderface1vertical = fabsf(DotProduct(plane1->normal, up)) < 1;
		ladderface2vertical = fabsf(DotProduct(plane2->normal, up)) < 1;
		//there's only reachability between vertical ladder faces
		if (!ladderface1vertical && !ladderface2vertical) return false;
		//if both vertical ladder faces
		if (ladderface1vertical && ladderface2vertical
					//and the ladder faces do not make a sharp corner
					&& DotProduct(plane1->normal, plane2->normal) > 0.7
					//and the shared edge is not too vertical
					&& fabsf(DotProduct(sharededgevec, up)) < 1)
		{
			//Q2: a player only crouches on the ground, not on a ladder: no way from
			//where one stands into where one could only be crouched
			if (AAS_AreaCrouch(area1num) || !AAS_AreaCrouch(area2num))
			{
				//create a new reachability link
				lreach = AAS_AllocReachability();
				if (!lreach) return false;
				lreach->areanum = area2num;
				lreach->facenum = ladderface1num;
				lreach->edgenum = abs(sharededgenum);
				VectorCopy(area1point, lreach->start);
				//VectorCopy(area2point, lreach->end);
				VectorMA(area2point, -3, plane1->normal, lreach->end);
				lreach->traveltype = TRAVEL_LADDER;
				lreach->traveltime = 10;
				lreach->next = areareachability[area1num];
				areareachability[area1num] = lreach;
				//
				reach_ladder++;
			} //end if
			if (AAS_AreaCrouch(area2num) || !AAS_AreaCrouch(area1num))
			{
				//create a new reachability link
				lreach = AAS_AllocReachability();
				if (!lreach) return false;
				lreach->areanum = area1num;
				lreach->facenum = ladderface2num;
				lreach->edgenum = abs(sharededgenum);
				VectorCopy(area2point, lreach->start);
				//VectorCopy(area1point, lreach->end);
				VectorMA(area1point, -3, plane1->normal, lreach->end);
				lreach->traveltype = TRAVEL_LADDER;
				lreach->traveltime = 10;
				lreach->next = areareachability[area2num];
				areareachability[area2num] = lreach;
				//
				reach_ladder++;
			} //end if
			//
			return true;
		} //end if
		//if the second ladder face is also a ground face
		//create ladder end (just ladder) reachability and
		//walk off a ladder (ledge) reachability
		if (ladderface1vertical && (ladderface2->faceflags & FACE_GROUND))
		{
			//create a new reachability link
			lreach = AAS_AllocReachability();
			if (!lreach) return false;
			lreach->areanum = area2num;
			lreach->facenum = ladderface1num;
			lreach->edgenum = abs(sharededgenum);
			VectorCopy(area1point, lreach->start);
			VectorCopy(area2point, lreach->end);
			lreach->end[2] += 16;
			VectorMA(lreach->end, -15, plane1->normal, lreach->end);
			lreach->traveltype = TRAVEL_LADDER;
			lreach->traveltime = 10;
			lreach->next = areareachability[area1num];
			areareachability[area1num] = lreach;
			//
			reach_ladder++;
			//
			VectorAdd(area1point, plane1->normal, start);
			falltime = AAS_LadderFallTime(start, plane1->normal, (area1point[2] + area2point[2]) * 0.5);
			if (falltime < 0) return true;
			//create a new reachability link
			lreach = AAS_AllocReachability();
			if (!lreach) return false;
			lreach->areanum = area1num;
			lreach->facenum = ladderface2num;
			lreach->edgenum = abs(sharededgenum);
			VectorCopy(area2point, lreach->start);
			VectorCopy(area1point, lreach->end);
			lreach->traveltype = TRAVEL_WALKOFFLEDGE;
			lreach->traveltime = 10 + falltime;
			lreach->next = areareachability[area2num];
			areareachability[area2num] = lreach;
			//
			reach_walkoffledge++;
			//
			return true;
		} //end if
		//
		if (ladderface1vertical)
		{
			//find lowest edge of the ladder face
			lowestpoint[2] = 99999;
			for (i = 0; i < ladderface1->numedges; i++)
			{
				edge1num = abs(aasworld.edgeindex[ladderface1->firstedge + i]);
				edge1 = &aasworld.edges[edge1num];
				//
				VectorCopy(aasworld.vertexes[edge1->v[0]], v1);
				VectorCopy(aasworld.vertexes[edge1->v[1]], v2);
				//
				VectorAdd(v1, v2, mid);
				VectorScale(mid, 0.5, mid);
				//
				if (mid[2] < lowestpoint[2])
				{
					VectorCopy(mid, lowestpoint);
					lowestedgenum = edge1num;
				} //end if
			} //end for
			//
			plane1 = &aasworld.planes[ladderface1->planenum];
			//trace down in the middle of this edge
			VectorMA(lowestpoint, 5, plane1->normal, start);
			VectorCopy(start, end);
			start[2] += 5;
			end[2] -= 100;
			//trace without entity collision
			trace = AAS_TraceClientBBox(start, end, PRESENCE_NORMAL, -1);
			//
			//
#ifdef REACH_DEBUG
			if (trace.startsolid)
			{
				Log_Write("trace from area %d started in solid\r\n", area1num);
			} //end if
#endif //REACH_DEBUG
			//
			trace.endpos[2] += 1;
			area2num = AAS_PointAreaNum(trace.endpos);
			//
			area2 = &aasworld.areas[area2num];
			for (i = 0; i < area2->numfaces; i++)
			{
				face2num = aasworld.faceindex[area2->firstface + i];
				face2 = &aasworld.faces[abs(face2num)];
				//
				if (face2->faceflags & FACE_LADDER)
				{
					plane2 = &aasworld.planes[face2->planenum];
					if (fabsf(DotProduct(plane2->normal, up)) < 1) break;
				} //end if
			} //end for
			//if from another area without vertical ladder faces
			//Q2: and from an area at all, since a trace ending in none gives area 0
			if (area2num && i >= area2->numfaces && area2num != area1num &&
						//the reachabilities shouldn't exist already
						!AAS_ReachabilityExists(area1num, area2num) &&
						!AAS_ReachabilityExists(area2num, area1num))
			{
				//if the height is jumpable
				if (start[2] - trace.endpos[2] < maxjumpheight)
				{
					//create a new reachability link
					lreach = AAS_AllocReachability();
					if (!lreach) return false;
					lreach->areanum = area2num;
					lreach->facenum = ladderface1num;
					lreach->edgenum = lowestedgenum;
					VectorCopy(lowestpoint, lreach->start);
					VectorCopy(trace.endpos, lreach->end);
					lreach->traveltype = TRAVEL_LADDER;
					lreach->traveltime = 10;
					lreach->next = areareachability[area1num];
					areareachability[area1num] = lreach;
					//
					reach_ladder++;
					//create a new reachability link
					lreach = AAS_AllocReachability();
					if (!lreach) return false;
					lreach->areanum = area1num;
					lreach->facenum = ladderface1num;
					lreach->edgenum = lowestedgenum;
					VectorCopy(trace.endpos, lreach->start);
					//get the end point a little bit into the ladder
					VectorMA(lowestpoint, -5, plane1->normal, lreach->end);
					//get the end point a little higher
					lreach->end[2] += 10;
					lreach->traveltype = TRAVEL_JUMP;
					lreach->traveltime = 10;
					lreach->next = areareachability[area2num];
					areareachability[area2num] = lreach;
					//
					reach_jump++;	
					//
					return true;
#ifdef REACH_DEBUG
					Log_Write("jump up to ladder reach between %d and %d\r\n", area2num, area1num);
#endif //REACH_DEBUG
				} //end if
#ifdef REACH_DEBUG
				else Log_Write("jump too high between area %d and %d\r\n", area2num, area1num);
#endif //REACH_DEBUG
			} //end if
			/*//if slime or lava below the ladder
			//try jump reachability from far towards the ladder
			if (aasworld.areasettings[area2num].contents & (AREACONTENTS_SLIME
													| AREACONTENTS_LAVA))
			{
				for (i = 20; i <= 120; i += 20)
				{
					//trace down in the middle of this edge
					VectorMA(lowestpoint, i, plane1->normal, start);
					VectorCopy(start, end);
					start[2] += 5;
					end[2] -= 100;
					//trace without entity collision
					trace = AAS_TraceClientBBox(start, end, PRESENCE_NORMAL, -1);
					//
					if (trace.startsolid) break;
					trace.endpos[2] += 1;
					area2num = AAS_PointAreaNum(trace.endpos);
					if (area2num == area1num) continue;
					//
					if (start[2] - trace.endpos[2] > maxjumpheight) continue;
					if (aasworld.areasettings[area2num].contents & (AREACONTENTS_SLIME
												| AREACONTENTS_LAVA)) continue;
					//
					//create a new reachability link
					lreach = AAS_AllocReachability();
					if (!lreach) return false;
					lreach->areanum = area1num;
					lreach->facenum = ladderface1num;
					lreach->edgenum = lowestedgenum;
					VectorCopy(trace.endpos, lreach->start);
					VectorCopy(lowestpoint, lreach->end);
					lreach->end[2] += 5;
					lreach->traveltype = TRAVEL_JUMP;
					lreach->traveltime = 10;
					lreach->next = areareachability[area2num];
					areareachability[area2num] = lreach;
					//
					reach_jump++;
					//
					Log_Write("jump far to ladder reach between %d and %d\r\n", area2num, area1num);
					//
					break;
				} //end for
			} //end if*/
		} //end if
	} //end if
	return false;
} //end of the function AAS_Reachability_Ladder
//===========================================================================
// Quake II: the area somebody falls into from the given point.  Where the game
// puts a player down his box can touch the walls or the floor.  The point is
// then on a plane of the AAS, where a trace and a lookup do not always agree
// on the side, so try a little to the sides and higher up as well
//
// Parameter:				point		: where he starts
//								maxheight	: how much higher than that to try
//								distance	: how far to look down
//								endpos		: where he ends up
// Returns:					number of the area, 0 if there is no floor
// Changes Globals:		-
//===========================================================================
static int AAS_DropIntoArea(vec3_t point, int maxheight, float distance, vec3_t endpos)
{
	static const int offset[9][2] = {
		{0, 0}, {1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {1, -1}, {-1, 1}, {-1, -1}
	};
	int i, height, areanum;
	vec3_t start, end;
	aas_trace_t trace;

	for (height = 0; height <= maxheight; height++)
	{
		for (i = 0; i < 9; i++)
		{
			VectorSet(start, point[0] + offset[i][0], point[1] + offset[i][1], point[2] + height);
			if (!AAS_PointAreaNum(start)) continue;
			VectorCopy(start, end);
			end[2] = point[2] - distance;
			trace = AAS_TraceClientBBox(start, end, PRESENCE_CROUCH, -1);
			if (trace.startsolid || trace.fraction >= 1) continue;
			areanum = AAS_PointAreaNum(trace.endpos);
			if (!areanum) continue;
			VectorCopy(trace.endpos, endpos);
			return areanum;
		} //end for
	} //end for
	return 0;
} //end of the function AAS_DropIntoArea
//===========================================================================
// Quake II: where somebody ends up who a misc_teleporter sends to an entity
// with the given targetname.  g_misc.c teleporter_touch puts a player 10 above
// the entity, without velocity.  When that is on another misc_teleporter
// the next frame sends him on from there, and so on
//
// Parameter:				target		: targetname of the destination
//								endpos		: where he comes to a stand
//								traveltime	: penalty for the damage of a fall and for having to
//											  crouch
// Returns:					number of the area he stands in, 0 if there is none
// Changes Globals:		-
//===========================================================================
#define MAX_TELEPORTCHAIN			8
#define MAX_PADAREAS				64
//a bot that gets nowhere crouches after two seconds (Q2BotUnstick)
#define TELEPORT_CROUCHTIME			200

static int AAS_TeleporterDestination(char *target, vec3_t endpos, int *traveltime)
{
	int i, j, ent, dest, hops, areanum, crouch;
	char classname[MAX_EPAIRKEY], targetname[MAX_EPAIRKEY], next[MAX_EPAIRKEY];
	vec3_t origin, arrival, start, mins, maxs;
	bsp_trace_t bsptrace;

	Q_strncpyz(next, target, sizeof(next));
	*traveltime = 0;
	for (hops = 0; hops < MAX_TELEPORTCHAIN; hops++)
	{
		//any entity will do as a destination
		for (dest = AAS_NextBSPEntity(0); dest; dest = AAS_NextBSPEntity(dest))
		{
			if (!AAS_ValueForBSPEpairKey(dest, "targetname", targetname, MAX_EPAIRKEY)) continue;
			if (!Q_stricmp(targetname, next)) break;
		} //end for
		if (!dest)
		{
			botimport.Print(PRT_ERROR, "teleporter without misc_teleporter_dest (%s)\n", next);
			return 0;
		} //end if
		if (!AAS_VectorForBSPEpairKey(dest, "origin", arrival))
		{
			botimport.Print(PRT_ERROR, "teleporter destination (%s) without origin\n", next);
			return 0;
		} //end if
		arrival[2] += 10;
		//some destinations are in the floor.  A player gets out of it by walking:
		//every move is tried one step higher as well (Q2's pmove.c
		//PM_StepSlideMove).  With his head in something he has to crouch, and in
		//anything else he is stuck.  Touching a wall does no harm
		for (i = 0; i < 4; i++)
		{
			AAS_PresenceTypeBoundingBox((i & 1) ? PRESENCE_CROUCH : PRESENCE_NORMAL, mins, maxs);
			for (j = 0; j < 3; j++)
			{
				mins[j] += 1;
				maxs[j] -= 1;
			} //end for
			VectorCopy(arrival, start);
			if (i >= 2) start[2] += aassettings.phys_maxstep;
			bsptrace = AAS_Trace(start, mins, maxs, start, -1, CONTENTS_SOLID|CONTENTS_PLAYERCLIP);
			if (!bsptrace.startsolid) break;
		} //end for
		if (i >= 4)
		{
			botimport.Print(PRT_ERROR, "teleporter destination (%s) in solid\n", next);
			return 0;
		} //end if
		crouch = i & 1;
		//down to the floor
		areanum = AAS_DropIntoArea(arrival, i >= 2 ? (int) aassettings.phys_maxstep : 8, 4096, endpos);
		if (!areanum)
		{
			botimport.Print(PRT_ERROR, "teleporter destination (%s) not in an area\n", next);
			return 0;
		} //end if
		//another teleporter there?
		for (ent = AAS_NextBSPEntity(0); ent; ent = AAS_NextBSPEntity(ent))
		{
			if (!AAS_ValueForBSPEpairKey(ent, "classname", classname, MAX_EPAIRKEY)) continue;
			if (strcmp(classname, "misc_teleporter")) continue;
			if (!AAS_VectorForBSPEpairKey(ent, "origin", origin)) continue;
			//the trigger is 8 around the origin and 8 to 24 above it, the
			//player 16 around his origin and 24 below to 32 above it, and the
			//game takes both 1 larger to all sides (sv_world.c SV_LinkEdict)
			if (fabs(arrival[0] - origin[0]) > 26 || fabs(arrival[1] - origin[1]) > 26) continue;
			if (arrival[2] + 32 + 2 < origin[2] + 8 || endpos[2] - 24 - 2 > origin[2] + 24) continue;
			if (AAS_ValueForBSPEpairKey(ent, "target", next, MAX_EPAIRKEY)) break;
		} //end for
		if (ent) continue;
		//
		if (crouch) *traveltime += TELEPORT_CROUCHTIME;
		if (!AAS_AreaSwim(areanum)) *traveltime += AAS_FallTime(AAS_FallDelta(arrival[2] - endpos[2]));
		return areanum;
	} //end for
	botimport.Print(PRT_ERROR, "teleporters send each other around (%s)\n", target);
	return 0;
} //end of the function AAS_TeleporterDestination
//===========================================================================
// Quake II: true if a trigger_always removes the entity as the level starts.
// Of a misc_teleporter that takes the solid pad away, its trigger stays
//
// Parameter:				ent			: BSP entity
// Returns:				-
// Changes Globals:		-
//===========================================================================
static int AAS_RemovedAtStart(int ent)
{
	int i;
	char classname[MAX_EPAIRKEY], targetname[MAX_EPAIRKEY], killtarget[MAX_EPAIRKEY];

	if (!AAS_ValueForBSPEpairKey(ent, "targetname", targetname, MAX_EPAIRKEY)) return false;
	for (i = AAS_NextBSPEntity(0); i; i = AAS_NextBSPEntity(i))
	{
		if (!AAS_ValueForBSPEpairKey(i, "classname", classname, MAX_EPAIRKEY)) continue;
		if (strcmp(classname, "trigger_always")) continue;
		if (!AAS_ValueForBSPEpairKey(i, "killtarget", killtarget, MAX_EPAIRKEY)) continue;
		if (!Q_stricmp(killtarget, targetname)) return true;
	} //end for
	return false;
} //end of the function AAS_RemovedAtStart
//===========================================================================
// Quake II: links from a misc_teleporter to its destination.  bspc makes
// teleporter areas where a player touches the trigger.  Where the trigger or
// the pad is over the head of the bot it has to jump, from the floor below
//
// Parameter:				ent			: BSP entity of the teleporter
// Returns:				-
// Changes Globals:		-
//===========================================================================
static void AAS_Reachability_MiscTeleporter(int ent)
{
	int i, area2num, traveltime, areas[MAX_PADAREAS + 1], numareas, onfloor;
	float height;
	char target[MAX_EPAIRKEY];
	vec3_t origin, destorigin, mins, maxs, mid, end;
	aas_lreachability_t *lreach;
	aas_link_t *linked, *link;

	if (!AAS_VectorForBSPEpairKey(ent, "origin", origin))
	{
		botimport.Print(PRT_ERROR, "misc_teleporter without origin\n");
		return;
	} //end if
	if (!AAS_ValueForBSPEpairKey(ent, "target", target, MAX_EPAIRKEY))
	{
		botimport.Print(PRT_ERROR, "misc_teleporter at %1.0f %1.0f %1.0f without target\n",
							origin[0], origin[1], origin[2]);
		return;
	} //end if
	area2num = AAS_TeleporterDestination(target, destorigin, &traveltime);
	if (!area2num) return;
	//the trigger is 8 around the origin and 8 to 24 above it.  The game takes it
	//1 larger to all sides, and the player who touches it too (sv_world.c
	//SV_LinkEdict).  boss2 has two behind thin walls, for somebody who leans
	//against the wall
	VectorSet(mins, origin[0] - 10, origin[1] - 10, origin[2] + 6);
	VectorSet(maxs, origin[0] + 10, origin[1] + 10, origin[2] + 26);
	VectorSet(mid, origin[0], origin[1], origin[2] + 16);
	//link an invalid (-1) entity
	linked = AAS_LinkEntityClientBBox(mins, maxs, -1, PRESENCE_NORMAL);
	numareas = 0;
	onfloor = false;
	for (link = linked; link; link = link->next_area)
	{
		if (!AAS_AreaTeleporter(link->areanum)) continue;
		if (AAS_AreaGrounded(link->areanum) || AAS_AreaSwim(link->areanum)) onfloor = true;
		if (numareas < MAX_PADAREAS) areas[numareas++] = link->areanum;
	} //end for
	//unlink the invalid entity
	AAS_UnlinkFromAreas(linked);
	//not in reach from the floor: how high the origin may be over the one of a
	//bot that jumps up to the trigger, whose head is 32 higher and has to get to
	//8, or onto the solid pad, whose top is 16 below
	if (!onfloor)
	{
		if (AAS_RemovedAtStart(ent)) height = aassettings.phys_maxbarrier + 24;
		else height = aassettings.phys_maxbarrier - 7;
		areas[numareas] = AAS_DropIntoArea(origin, 0, height, end);
		if (areas[numareas] && AAS_AreaGrounded(areas[numareas])) numareas++;
	} //end if
	if (!numareas)
	{
		botimport.Print(PRT_WARNING, "no way onto the misc_teleporter at %1.0f %1.0f %1.0f\n",
							origin[0], origin[1], origin[2]);
		return;
	} //end if
	//
	for (i = 0; i < numareas; i++)
	{
		if (areas[i] == area2num) continue;
		//create a new reachability link
		lreach = AAS_AllocReachability();
		if (!lreach) break;
		lreach->areanum = area2num;
		lreach->facenum = 0;
		lreach->edgenum = 0;
		VectorCopy(mid, lreach->start);
		VectorCopy(destorigin, lreach->end);
		lreach->traveltype = TRAVEL_TELEPORT;
		lreach->traveltype |= AAS_TravelFlagsForTeam(ent);
		lreach->traveltime = aassettings.rs_teleport + traveltime;
		lreach->next = areareachability[areas[i]];
		areareachability[areas[i]] = lreach;
		//
		reach_teleport++;
	} //end for
} //end of the function AAS_Reachability_MiscTeleporter
//===========================================================================
//
// Parameter:			-
// Returns:				-
// Changes Globals:		-
//===========================================================================
int AAS_TravelFlagsForTeam(int ent)
{
	int notteam;

	if (!AAS_IntForBSPEpairKey(ent, "bot_notteam", &notteam))
		return 0;
	if (notteam == 1)
		return TRAVELFLAG_NOTTEAM1;
	if (notteam == 2)
		return TRAVELFLAG_NOTTEAM2;
	return 0;
} //end of the function AAS_TravelFlagsForTeam
//===========================================================================
// create possible teleporter reachabilities
// this is very game dependent.... :(
//
// classname = trigger_multiple or trigger_teleport
// target = "t1"
//
// classname = target_teleporter
// targetname = "t1"
// target = "t2"
//
// classname = misc_teleporter_dest
// targetname = "t2"
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
void AAS_Reachability_Teleport(void)
{
	int area1num, area2num;
	char target[MAX_EPAIRKEY], targetname[MAX_EPAIRKEY];
	char classname[MAX_EPAIRKEY], model[MAX_EPAIRKEY];
	int ent, dest;
	float angle;
	vec3_t origin, destorigin, mins, maxs, end, angles;
	vec3_t mid, velocity, cmdmove;
	aas_lreachability_t *lreach;
	aas_clientmove_t move;
	aas_trace_t trace;
	aas_link_t *areas, *link;

	for (ent = AAS_NextBSPEntity(0); ent; ent = AAS_NextBSPEntity(ent))
	{
		if (!AAS_ValueForBSPEpairKey(ent, "classname", classname, MAX_EPAIRKEY)) continue;
		if (!strcmp(classname, "trigger_multiple"))
		{
			AAS_ValueForBSPEpairKey(ent, "model", model, MAX_EPAIRKEY);
//#ifdef REACH_DEBUG
			botimport.Print(PRT_MESSAGE, "trigger_multiple model = \"%s\"\n", model);
//#endif REACH_DEBUG
			VectorClear(angles);
			AAS_BSPModelMinsMaxsOrigin(atoi(model+1), angles, mins, maxs, origin);
			//
			if (!AAS_ValueForBSPEpairKey(ent, "target", target, MAX_EPAIRKEY))
			{
				botimport.Print(PRT_ERROR, "trigger_multiple at %1.0f %1.0f %1.0f without target\n",
									origin[0], origin[1], origin[2]);
				continue;
			} //end if
			for (dest = AAS_NextBSPEntity(0); dest; dest = AAS_NextBSPEntity(dest))
			{
				if (!AAS_ValueForBSPEpairKey(dest, "classname", classname, MAX_EPAIRKEY)) continue;
				if (!strcmp(classname, "target_teleporter"))
				{
					if (!AAS_ValueForBSPEpairKey(dest, "targetname", targetname, MAX_EPAIRKEY)) continue;
					if (!strcmp(targetname, target))
					{
						break;
					} //end if
				} //end if
			} //end for
			if (!dest)
			{
				continue;
			} //end if
			if (!AAS_ValueForBSPEpairKey(dest, "target", target, MAX_EPAIRKEY))
			{
				botimport.Print(PRT_ERROR, "target_teleporter without target\n");
				continue;
			} //end if
		} //end else
		else if (!strcmp(classname, "trigger_teleport"))
		{
			AAS_ValueForBSPEpairKey(ent, "model", model, MAX_EPAIRKEY);
//#ifdef REACH_DEBUG
			botimport.Print(PRT_MESSAGE, "trigger_teleport model = \"%s\"\n", model);
//#endif REACH_DEBUG
			VectorClear(angles);
			AAS_BSPModelMinsMaxsOrigin(atoi(model+1), angles, mins, maxs, origin);
			//
			if (!AAS_ValueForBSPEpairKey(ent, "target", target, MAX_EPAIRKEY))
			{
				botimport.Print(PRT_ERROR, "trigger_teleport at %1.0f %1.0f %1.0f without target\n",
									origin[0], origin[1], origin[2]);
				continue;
			} //end if
		} //end if
		//Quake II teleporter: a point entity the game spawns its trigger around
		//(g_misc.c SP_misc_teleporter), with no brush to give it a teleporter area
		else if (!strcmp(classname, "misc_teleporter"))
		{
			AAS_Reachability_MiscTeleporter(ent);
			continue;
		} //end else if
		else
		{
			continue;
		} //end else
		//
		for (dest = AAS_NextBSPEntity(0); dest; dest = AAS_NextBSPEntity(dest))
		{
			//classname should be misc_teleporter_dest
			//but I've also seen target_position and actually any
			//entity could be used... burp
			if (AAS_ValueForBSPEpairKey(dest, "targetname", targetname, MAX_EPAIRKEY))
			{
				if (!strcmp(targetname, target))
				{
					break;
				} //end if
			} //end if
		} //end for
		if (!dest)
		{
			botimport.Print(PRT_ERROR, "teleporter without misc_teleporter_dest (%s)\n", target);
			continue;
		} //end if
		if (!AAS_VectorForBSPEpairKey(dest, "origin", destorigin))
		{
			botimport.Print(PRT_ERROR, "teleporter destination (%s) without origin\n", target);
			continue;
		} //end if
		//
		area2num = AAS_PointAreaNum(destorigin);
		//if not teleported into a teleporter or into a jumppad
		if (!AAS_AreaTeleporter(area2num) && !AAS_AreaJumpPad(area2num))
		{
			VectorCopy(destorigin, end);
			end[2] -= 64;
			trace = AAS_TraceClientBBox(destorigin, end, PRESENCE_CROUCH, -1);
			if (trace.startsolid)
			{
				botimport.Print(PRT_ERROR, "teleporter destination (%s) in solid\n", target);
				continue;
			} //end if
			/*
			area2num = AAS_PointAreaNum(trace.endpos);
			//
			if (!AAS_AreaTeleporter(area2num) &&
				!AAS_AreaJumpPad(area2num) &&
				!AAS_AreaGrounded(area2num))
			{
				VectorCopy(trace.endpos, destorigin);
			}
			else*/
			{
				//predict where you'll end up
				AAS_FloatForBSPEpairKey(dest, "angle", &angle);
				if (angle)
				{
					VectorSet(angles, 0, angle, 0);
					AngleVectors(angles, velocity, NULL, NULL);
					VectorScale(velocity, 400, velocity);
				} //end if
				else
				{
					VectorClear(velocity);
				} //end else
				VectorClear(cmdmove);
				AAS_PredictClientMovement(&move, -1, destorigin, PRESENCE_NORMAL, false,
										velocity, cmdmove, 0, 30, 0.1f,
										SE_HITGROUND|SE_ENTERWATER|SE_ENTERSLIME|
										SE_ENTERLAVA|SE_HITGROUNDDAMAGE|SE_TOUCHJUMPPAD|SE_TOUCHTELEPORTER, 0, false); //true);
				area2num = AAS_PointAreaNum(move.endpos);
				if (move.stopevent & (SE_ENTERSLIME|SE_ENTERLAVA))
				{
					botimport.Print(PRT_WARNING, "teleported into slime or lava at dest %s\n", target);
				} //end if
				VectorCopy(move.endpos, destorigin);
			} //end else
		} //end if
		//
		//botimport.Print(PRT_MESSAGE, "teleporter brush origin at %f %f %f\n", origin[0], origin[1], origin[2]);
		//botimport.Print(PRT_MESSAGE, "teleporter brush mins = %f %f %f\n", mins[0], mins[1], mins[2]);
		//botimport.Print(PRT_MESSAGE, "teleporter brush maxs = %f %f %f\n", maxs[0], maxs[1], maxs[2]);
		VectorAdd(origin, mins, mins);
		VectorAdd(origin, maxs, maxs);
		//
		VectorAdd(mins, maxs, mid);
		VectorScale(mid, 0.5, mid);
		//link an invalid (-1) entity
		areas = AAS_LinkEntityClientBBox(mins, maxs, -1, PRESENCE_CROUCH);
		if (!areas) botimport.Print(PRT_MESSAGE, "trigger_multiple not in any area\n");
		//
		for (link = areas; link; link = link->next_area)
		{
			//if (!AAS_AreaGrounded(link->areanum)) continue;
			if (!AAS_AreaTeleporter(link->areanum)) continue;
			//
			area1num = link->areanum;
			//create a new reachability link
			lreach = AAS_AllocReachability();
			if (!lreach) break;
			lreach->areanum = area2num;
			lreach->facenum = 0;
			lreach->edgenum = 0;
			VectorCopy(mid, lreach->start);
			VectorCopy(destorigin, lreach->end);
			lreach->traveltype = TRAVEL_TELEPORT;
			lreach->traveltype |= AAS_TravelFlagsForTeam(ent);
			lreach->traveltime = aassettings.rs_teleport;
			lreach->next = areareachability[area1num];
			areareachability[area1num] = lreach;
			//
			reach_teleport++;
		} //end for
		//unlink the invalid entity
		AAS_UnlinkFromAreas(areas);
	} //end for
} //end of the function AAS_Reachability_Teleport
//===========================================================================
// create possible elevator (func_plat) reachabilities
// this is very game dependent.... :(
//
// Parameter:			-
// Returns:				-
// Changes Globals:		-
//===========================================================================
void AAS_Reachability_Elevator(void)
{
	int area1num, area2num, modelnum, i, j, k, l, n, p;
	float lip, height, speed;
	char model[MAX_EPAIRKEY], classname[MAX_EPAIRKEY];
	int ent;
	vec3_t mins, maxs, origin, angles = {0, 0, 0};
	vec3_t pos1, pos2, mids, platbottom, plattop;
	vec3_t bottomorg, toporg, start, end, dir;
	vec_t xvals[8], yvals[8], xvals_top[8], yvals_top[8];
	aas_lreachability_t *lreach;
	aas_trace_t trace;

#ifdef REACH_DEBUG
	Log_Write("AAS_Reachability_Elevator\r\n");
#endif //REACH_DEBUG
	for (ent = AAS_NextBSPEntity(0); ent; ent = AAS_NextBSPEntity(ent))
	{
		if (!AAS_ValueForBSPEpairKey(ent, "classname", classname, MAX_EPAIRKEY)) continue;
		if (!strcmp(classname, "func_plat") || !strcmp(classname, "func_plat2"))
		{
#ifdef REACH_DEBUG
			Log_Write("found func plat\r\n");
#endif //REACH_DEBUG
			if (!AAS_ValueForBSPEpairKey(ent, "model", model, MAX_EPAIRKEY))
			{
				botimport.Print(PRT_ERROR, "%s without model\n", classname);
				continue;
			} //end if
			//get the model number, and skip the leading *
			modelnum = atoi(model+1);
			if (modelnum <= 0)
			{
				botimport.Print(PRT_ERROR, "%s with invalid model number\n", classname);
				continue;
			} //end if
			//get the mins, maxs and origin of the model
			//NOTE: the origin is usually (0,0,0) and the mins and maxs
			//      are the absolute mins and maxs
			AAS_BSPModelMinsMaxsOrigin(modelnum, angles, mins, maxs, origin);
			//
			AAS_VectorForBSPEpairKey(ent, "origin", origin);
			//pos1 is the top position, pos2 is the bottom
			VectorCopy(origin, pos1);
			VectorCopy(origin, pos2);
			//get the lip of the plat
			AAS_FloatForBSPEpairKey(ent, "lip", &lip);
			//get the movement height of the plat
			AAS_FloatForBSPEpairKey(ent, "height", &height);
			//get the speed of the plat
			AAS_FloatForBSPEpairKey(ent, "speed", &speed);
			if (!speed) speed = 200;
			if (!strcmp(classname, "func_plat2"))
			{
				//Rogue's SP_func_plat2: no default lip, the lip counts against
				//the height, and twice the speed in deathmatch
				if (height) height -= lip;
				else height = (maxs[2] - mins[2]) - lip;
				speed *= 2;
			} //end if
			else
			{
				if (!lip) lip = 8;
				if (!height) height = (maxs[2] - mins[2]) - lip;
			} //end else
			//get bottom position below pos1
			pos2[2] -= height;
			//
			//get a point just above the plat in the bottom position
			VectorAdd(mins, maxs, mids);
			VectorMA(pos2, 0.5, mids, platbottom);
			platbottom[2] = maxs[2] - (pos1[2] - pos2[2]) + 2;
			//get a point just above the plat in the top position
			VectorAdd(mins, maxs, mids);
			VectorMA(pos2, 0.5, mids, plattop);
			plattop[2] = maxs[2] + 2;
			//
			/*if (!area1num)
			{
				Log_Write("no grounded area near plat bottom\r\n");
				continue;
			} //end if*/
			//get the mins and maxs a little larger
			for (i = 0; i < 3; i++)
			{
				mins[i] -= 1;
				maxs[i] += 1;
			} //end for
			//
			//botimport.Print(PRT_MESSAGE, "platbottom[2] = %1.1f plattop[2] = %1.1f\n", platbottom[2], plattop[2]);
			//
			VectorAdd(mins, maxs, mids);
			VectorScale(mids, 0.5, mids);
			//
			xvals[0] = mins[0]; xvals[1] = mids[0]; xvals[2] = maxs[0]; xvals[3] = mids[0];
			yvals[0] = mids[1]; yvals[1] = maxs[1]; yvals[2] = mids[1]; yvals[3] = mins[1];
			//
			xvals[4] = mins[0]; xvals[5] = maxs[0]; xvals[6] = maxs[0]; xvals[7] = mins[0];
			yvals[4] = maxs[1]; yvals[5] = maxs[1]; yvals[6] = mins[1]; yvals[7] = mins[1];
			//find adjacent areas around the bottom of the plat
			for (i = 0; i < 9; i++)
			{
				if (i < 8) //check at the sides of the plat
				{
					bottomorg[0] = origin[0] + xvals[i];
					bottomorg[1] = origin[1] + yvals[i];
					bottomorg[2] = platbottom[2] + 16;
					//get a grounded or swim area near the plat in the bottom position
					area1num = AAS_PointAreaNum(bottomorg);
					for (k = 0; k < 16; k++)
					{
						if (area1num)
						{
							if (AAS_AreaGrounded(area1num) || AAS_AreaSwim(area1num)) break;
						} //end if
						bottomorg[2] += 4;
						area1num = AAS_PointAreaNum(bottomorg);
					} //end if
					//if in solid
					if (k >= 16)
					{
						continue;
					} //end if
				} //end if
				else //at the middle of the plat
				{
					VectorCopy(plattop, bottomorg);
					bottomorg[2] += 24;
					area1num = AAS_PointAreaNum(bottomorg);
					if (!area1num) continue;
					VectorCopy(platbottom, bottomorg);
					bottomorg[2] += 24;
				} //end else
				//look at adjacent areas around the top of the plat
				//make larger steps to outside the plat every time
				for (n = 0; n < 3; n++)
				{
					for (k = 0; k < 3; k++)
					{
						mins[k] -= 4;
						maxs[k] += 4;
					} //end for
					xvals_top[0] = mins[0]; xvals_top[1] = mids[0]; xvals_top[2] = maxs[0]; xvals_top[3] = mids[0];
					yvals_top[0] = mids[1]; yvals_top[1] = maxs[1]; yvals_top[2] = mids[1]; yvals_top[3] = mins[1];
					//
					xvals_top[4] = mins[0]; xvals_top[5] = maxs[0]; xvals_top[6] = maxs[0]; xvals_top[7] = mins[0];
					yvals_top[4] = maxs[1]; yvals_top[5] = maxs[1]; yvals_top[6] = mins[1]; yvals_top[7] = mins[1];
					//
					for (j = 0; j < 8; j++)
					{
						toporg[0] = origin[0] + xvals_top[j];
						toporg[1] = origin[1] + yvals_top[j];
						toporg[2] = plattop[2] + 16;
						//get a grounded or swim area near the plat in the top position
						area2num = AAS_PointAreaNum(toporg);
						for (l = 0; l < 16; l++)
						{
							if (area2num)
							{
								if (AAS_AreaGrounded(area2num) || AAS_AreaSwim(area2num))
								{
									VectorCopy(plattop, start);
									start[2] += 32;
									VectorCopy(toporg, end);
									end[2] += 1;
									trace = AAS_TraceClientBBox(start, end, PRESENCE_CROUCH, -1);
									if (trace.fraction >= 1) break;
								} //end if
							} //end if
							toporg[2] += 4;
							area2num = AAS_PointAreaNum(toporg);
						} //end if
						//if in solid
						if (l >= 16) continue;
						//never create a reachability in the same area
						if (area2num == area1num) continue;
						//if the area isn't grounded
						if (!AAS_AreaGrounded(area2num)) continue;
						//if there already exists reachability between the areas
						if (AAS_ReachabilityExists(area1num, area2num)) continue;
						//if the reachability start is within the elevator bounding box
						VectorSubtract(bottomorg, platbottom, dir);
						VectorNormalize(dir);
						dir[0] = bottomorg[0] + 24 * dir[0];
						dir[1] = bottomorg[1] + 24 * dir[1];
						dir[2] = bottomorg[2];
						//
						for (p = 0; p < 3; p++)
							if (dir[p] < origin[p] + mins[p] || dir[p] > origin[p] + maxs[p]) break;
						if (p >= 3) continue;
						//create a new reachability link
						lreach = AAS_AllocReachability();
						if (!lreach) continue;
						lreach->areanum = area2num;
						//the facenum is the model number
						lreach->facenum = modelnum;
						//the edgenum is the height
						lreach->edgenum = (int) height;
						//
						VectorCopy(dir, lreach->start);
						VectorCopy(toporg, lreach->end);
						lreach->traveltype = TRAVEL_ELEVATOR;
						lreach->traveltype |= AAS_TravelFlagsForTeam(ent);
						lreach->traveltime = aassettings.rs_startelevator + height * 100 / speed;
						lreach->next = areareachability[area1num];
						areareachability[area1num] = lreach;
						//don't go any further to the outside
						n = 9999;
						//
#ifdef REACH_DEBUG
						Log_Write("elevator reach from %d to %d\r\n", area1num, area2num);
#endif //REACH_DEBUG
						//
						reach_elevator++;
					} //end for
				} //end for
			} //end for
		} //end if
	} //end for
} //end of the function AAS_Reachability_Elevator
//===========================================================================
//
// Parameter:			-
// Returns:				-
// Changes Globals:		-
//===========================================================================
aas_lreachability_t *AAS_FindFaceReachabilities(vec3_t *facepoints, int numpoints, aas_plane_t *plane, int towardsface)
{
	int i, j, k, l;
	int facenum, edgenum, bestfacenum;
	float *v1, *v2, *v3, *v4;
	float bestdist, speed, hordist, dist;
	vec3_t beststart = {0}, beststart2 = {0}, bestend = {0}, bestend2 = {0}, tmp, hordir, testpoint;
	aas_lreachability_t *lreach, *lreachabilities;
	aas_area_t *area;
	aas_face_t *face;
	aas_edge_t *edge;
	aas_plane_t *faceplane, *bestfaceplane;

	//
	lreachabilities = NULL;
	bestfacenum = 0;
	bestfaceplane = NULL;
	//
	for (i = 1; i < aasworld.numareas; i++)
	{
		area = &aasworld.areas[i];
		// get the shortest distance between one of the func_bob start edges and
		// one of the face edges of area1
		bestdist = 999999;
		for (j = 0; j < area->numfaces; j++)
		{
			facenum = aasworld.faceindex[area->firstface + j];
			face = &aasworld.faces[abs(facenum)];
			//if not a ground face
			if (!(face->faceflags & FACE_GROUND)) continue;
			//get the ground planes
			faceplane = &aasworld.planes[face->planenum];
			//
			for (k = 0; k < face->numedges; k++)
			{
				edgenum = abs(aasworld.edgeindex[face->firstedge + k]);
				edge = &aasworld.edges[edgenum];
				//calculate the minimum distance between the two edges
				v1 = aasworld.vertexes[edge->v[0]];
				v2 = aasworld.vertexes[edge->v[1]];
				//
				for (l = 0; l < numpoints; l++)
				{
					v3 = facepoints[l];
					v4 = facepoints[(l+1) % numpoints];
					dist = AAS_ClosestEdgePoints(v1, v2, v3, v4, faceplane, plane,
													beststart, bestend,
													beststart2, bestend2, bestdist);
					if (dist < bestdist)
					{
						bestfacenum = facenum;
						bestfaceplane = faceplane;
						bestdist = dist;
					} //end if
				} //end for
			} //end for
		} //end for
		//
		if (bestdist > 192) continue;
		//
		VectorMiddle(beststart, beststart2, beststart);
		VectorMiddle(bestend, bestend2, bestend);
		//
		if (!towardsface)
		{
			VectorCopy(beststart, tmp);
			VectorCopy(bestend, beststart);
			VectorCopy(tmp, bestend);
		} //end if
		//
		VectorSubtract(bestend, beststart, hordir);
		hordir[2] = 0;
		hordist = VectorLength(hordir);
		//
		if (hordist > 2 * AAS_MaxJumpDistance(aassettings.phys_jumpvel)) continue;
		//the end point should not be significantly higher than the start point
		if (bestend[2] - 32 > beststart[2]) continue;
		//don't fall down too far
		if (bestend[2] < beststart[2] - 128) continue;
		//the distance should not be too far
		if (hordist > 32)
		{
			//check for walk off ledge
			if (!AAS_HorizontalVelocityForJump(0, beststart, bestend, &speed)) continue;
		} //end if
		//
		beststart[2] += 1;
		bestend[2] += 1;
		//
		if (towardsface) VectorCopy(bestend, testpoint);
		else VectorCopy(beststart, testpoint);
		if (bestfaceplane != NULL)
			testpoint[2] = (bestfaceplane->dist - DotProduct(bestfaceplane->normal, testpoint)) / bestfaceplane->normal[2];
		else
			testpoint[2] = 0;
		//
		if (!AAS_PointInsideFace(bestfacenum, testpoint, 0.1f))
		{
			//if the faces are not overlapping then only go down
			if (bestend[2] - 16 > beststart[2]) continue;
		} //end if
		lreach = AAS_AllocReachability();
		if (!lreach) return lreachabilities;
		lreach->areanum = i;
		lreach->facenum = 0;
		lreach->edgenum = 0;
		VectorCopy(beststart, lreach->start);
		VectorCopy(bestend, lreach->end);
		lreach->traveltype = 0;
		lreach->traveltime = 0;
		lreach->next = lreachabilities;
		lreachabilities = lreach;
#ifndef BSPC
		if (towardsface) AAS_PermanentLine(lreach->start, lreach->end, 1);
		else AAS_PermanentLine(lreach->start, lreach->end, 2);
#endif
	} //end for
	return lreachabilities;
} //end of the function AAS_FindFaceReachabilities
//===========================================================================
//
// Parameter:			-
// Returns:				-
// Changes Globals:		-
//===========================================================================
void AAS_Reachability_FuncBobbing(void)
{
	int ent, spawnflags, modelnum, axis;
	int i, numareas, areas[10];
	char classname[MAX_EPAIRKEY], model[MAX_EPAIRKEY];
	vec3_t origin, move_end, move_start, move_start_top, move_end_top;
	vec3_t mins, maxs, angles = {0, 0, 0};
	vec3_t start_edgeverts[4], end_edgeverts[4], mid;
	vec3_t org, start, end, dir, points[10];
	float height;
	aas_plane_t start_plane, end_plane;
	aas_lreachability_t *startreach, *endreach, *nextstartreach, *nextendreach, *lreach;
	aas_lreachability_t *firststartreach, *firstendreach;

	for (ent = AAS_NextBSPEntity(0); ent; ent = AAS_NextBSPEntity(ent))
	{
		if (!AAS_ValueForBSPEpairKey(ent, "classname", classname, MAX_EPAIRKEY)) continue;
		if (strcmp(classname, "func_bobbing")) continue;
		AAS_FloatForBSPEpairKey(ent, "height", &height);
		if (!height) height = 32;
		//
		if (!AAS_ValueForBSPEpairKey(ent, "model", model, MAX_EPAIRKEY))
		{
			botimport.Print(PRT_ERROR, "func_bobbing without model\n");
			continue;
		} //end if
		//get the model number, and skip the leading *
		modelnum = atoi(model+1);
		if (modelnum <= 0)
		{
			botimport.Print(PRT_ERROR, "func_bobbing with invalid model number\n");
			continue;
		} //end if
		//if the entity has an origin set then use it
		if (!AAS_VectorForBSPEpairKey(ent, "origin", origin))
			VectorSet(origin, 0, 0, 0);
		//
		AAS_BSPModelMinsMaxsOrigin(modelnum, angles, mins, maxs, NULL);
		//
		VectorAdd(mins, origin, mins);
		VectorAdd(maxs, origin, maxs);
		//
		VectorAdd(mins, maxs, mid);
		VectorScale(mid, 0.5, mid);
		VectorCopy(mid, origin);
		//
		VectorCopy(origin, move_end);
		VectorCopy(origin, move_start);
		//
		AAS_IntForBSPEpairKey(ent, "spawnflags", &spawnflags);
		// set the axis of bobbing
		if (spawnflags & 1) axis = 0;
		else if (spawnflags & 2) axis = 1;
		else axis = 2;
		//
		move_start[axis] -= height;
		move_end[axis] += height;
		//
		Log_Write("funcbob model %d, start = {%1.1f, %1.1f, %1.1f} end = {%1.1f, %1.1f, %1.1f}\n",
					modelnum, move_start[0], move_start[1], move_start[2], move_end[0], move_end[1], move_end[2]);
		//
#ifndef BSPC
		/*
		AAS_DrawPermanentCross(move_start, 4, 1);
		AAS_DrawPermanentCross(move_end, 4, 2);
		*/
#endif
		//
		for (i = 0; i < 4; i++)
		{
			VectorCopy(move_start, start_edgeverts[i]);
			start_edgeverts[i][2] += maxs[2] - mid[2]; //+ bbox maxs z
			start_edgeverts[i][2] += 24;	//+ player origin to ground dist
		} //end for
		start_edgeverts[0][0] += maxs[0] - mid[0];
		start_edgeverts[0][1] += maxs[1] - mid[1];
		start_edgeverts[1][0] += maxs[0] - mid[0];
		start_edgeverts[1][1] += mins[1] - mid[1];
		start_edgeverts[2][0] += mins[0] - mid[0];
		start_edgeverts[2][1] += mins[1] - mid[1];
		start_edgeverts[3][0] += mins[0] - mid[0];
		start_edgeverts[3][1] += maxs[1] - mid[1];
		//
		start_plane.dist = start_edgeverts[0][2];
		VectorSet(start_plane.normal, 0, 0, 1);
		//
		for (i = 0; i < 4; i++)
		{
			VectorCopy(move_end, end_edgeverts[i]);
			end_edgeverts[i][2] += maxs[2] - mid[2]; //+ bbox maxs z
			end_edgeverts[i][2] += 24;	//+ player origin to ground dist
		} //end for
		end_edgeverts[0][0] += maxs[0] - mid[0];
		end_edgeverts[0][1] += maxs[1] - mid[1];
		end_edgeverts[1][0] += maxs[0] - mid[0];
		end_edgeverts[1][1] += mins[1] - mid[1];
		end_edgeverts[2][0] += mins[0] - mid[0];
		end_edgeverts[2][1] += mins[1] - mid[1];
		end_edgeverts[3][0] += mins[0] - mid[0];
		end_edgeverts[3][1] += maxs[1] - mid[1];
		//
		end_plane.dist = end_edgeverts[0][2];
		VectorSet(end_plane.normal, 0, 0, 1);
		//
#ifndef BSPC
#if 0
		for (i = 0; i < 4; i++)
		{
			AAS_PermanentLine(start_edgeverts[i], start_edgeverts[(i+1)%4], 1);
			AAS_PermanentLine(end_edgeverts[i], end_edgeverts[(i+1)%4], 1);
		} //end for
#endif
#endif
		VectorCopy(move_start, move_start_top);
		move_start_top[2] += maxs[2] - mid[2] + 24; //+ bbox maxs z
		VectorCopy(move_end, move_end_top);
		move_end_top[2] += maxs[2] - mid[2] + 24; //+ bbox maxs z
		//
		if (!AAS_PointAreaNum(move_start_top)) continue;
		if (!AAS_PointAreaNum(move_end_top)) continue;
		//
		for (i = 0; i < 2; i++)
		{
			//
			if (i == 0)
			{
				firststartreach = AAS_FindFaceReachabilities(start_edgeverts, 4, &start_plane, true);
				firstendreach = AAS_FindFaceReachabilities(end_edgeverts, 4, &end_plane, false);
			} //end if
			else
			{
				firststartreach = AAS_FindFaceReachabilities(end_edgeverts, 4, &end_plane, true);
				firstendreach = AAS_FindFaceReachabilities(start_edgeverts, 4, &start_plane, false);
			} //end else
			//
			//create reachabilities from start to end
			for (startreach = firststartreach; startreach; startreach = nextstartreach)
			{
				nextstartreach = startreach->next;
				//
				//trace = AAS_TraceClientBBox(startreach->start, move_start_top, PRESENCE_NORMAL, -1);
				//if (trace.fraction < 1) continue;
				//
				for (endreach = firstendreach; endreach; endreach = nextendreach)
				{
					nextendreach = endreach->next;
					//
					//trace = AAS_TraceClientBBox(endreach->end, move_end_top, PRESENCE_NORMAL, -1);
					//if (trace.fraction < 1) continue;
					//
					Log_Write("funcbob reach from area %d to %d\n", startreach->areanum, endreach->areanum);
					//
					//
					if (i == 0) VectorCopy(move_start_top, org);
					else VectorCopy(move_end_top, org);
					VectorSubtract(startreach->start, org, dir);
					dir[2] = 0;
					VectorNormalize(dir);
					VectorCopy(startreach->start, start);
					VectorMA(startreach->start, 1, dir, start);
					start[2] += 1;
					VectorMA(startreach->start, 16, dir, end);
					end[2] += 1;
					//
					numareas = AAS_TraceAreas(start, end, areas, points, 10);
					if (numareas <= 0) continue;
					if (numareas > 1) VectorCopy(points[1], startreach->start);
					else VectorCopy(end, startreach->start);
					//
					if (!AAS_PointAreaNum(startreach->start)) continue;
					if (!AAS_PointAreaNum(endreach->end)) continue;
					//
					lreach = AAS_AllocReachability();
					lreach->areanum = endreach->areanum;
					if (i == 0) lreach->edgenum = ((int)move_start[axis] << 16) | ((int) move_end[axis] & 0x0000ffff);
					else lreach->edgenum = ((int)move_end[axis] << 16) | ((int) move_start[axis] & 0x0000ffff);
					lreach->facenum = (spawnflags << 16) | modelnum;
					VectorCopy(startreach->start, lreach->start);
					VectorCopy(endreach->end, lreach->end);
#ifndef BSPC
//					AAS_DrawArrow(lreach->start, lreach->end, LINECOLOR_BLUE, LINECOLOR_YELLOW);
//					AAS_PermanentLine(lreach->start, lreach->end, 1);
#endif
					lreach->traveltype = TRAVEL_FUNCBOB;
					lreach->traveltype |= AAS_TravelFlagsForTeam(ent);
					lreach->traveltime = aassettings.rs_funcbob;
					reach_funcbob++;
					lreach->next = areareachability[startreach->areanum];
					areareachability[startreach->areanum] = lreach;
					//
				} //end for
			} //end for
			for (startreach = firststartreach; startreach; startreach = nextstartreach)
			{
				nextstartreach = startreach->next;
				AAS_FreeReachability(startreach);
			} //end for
			for (endreach = firstendreach; endreach; endreach = nextendreach)
			{
				nextendreach = endreach->next;
				AAS_FreeReachability(endreach);
			} //end for
			//only go up with func_bobbing entities that go up and down
			if (!(spawnflags & 1) && !(spawnflags & 2)) break;
		} //end for
	} //end for
} //end of the function AAS_Reachability_FuncBobbing
//===========================================================================
// Q2: func_train paths.  A train moves its mins corner from path_corner to
// path_corner at a constant speed (g_func.c train_next; "speed", default
// 100), waits at a corner its "wait" and jumps to a corner with spawnflags 1.
// Trains that start on (no targetname) and go round a closed loop can be
// ridden: AAS_Reachability_FuncTrain (bspc) makes the rides and
// BotTravel_FuncTrain (be_ai_move.c) gets on and off.  Trains of the same
// size on the same loop share one path: a bot takes whichever comes first.
//===========================================================================
static aas_trainpath_t aas_trainpaths[MAX_TRAINPATHS];
static int aas_numtrainpaths;
static int aas_trainpathloaded;

static int AAS_FindPathCorner(char *targetname)
{
	int ent;
	char classname[MAX_EPAIRKEY], name[MAX_EPAIRKEY];

	if (!targetname[0]) return 0;
	for (ent = AAS_NextBSPEntity(0); ent; ent = AAS_NextBSPEntity(ent))
	{
		if (!AAS_ValueForBSPEpairKey(ent, "classname", classname, MAX_EPAIRKEY)) continue;
		if (strcmp(classname, "path_corner")) continue;
		if (!AAS_ValueForBSPEpairKey(ent, "targetname", name, MAX_EPAIRKEY)) continue;
		if (!strcmp(name, targetname)) return ent;
	} //end for
	return 0;
} //end of the function AAS_FindPathCorner

void AAS_InitTrainPaths(void)
{
	int ent, modelnum, spawnflags, corners[MAX_TRAINCORNERS * 2], numcorners;
	int i, j, k, loopstart, c, rot, same;
	char classname[MAX_EPAIRKEY], model[MAX_EPAIRKEY], target[MAX_EPAIRKEY];
	float speed, d;
	vec3_t mins, maxs, size, angles = {0, 0, 0};
	aas_trainpath_t *path, loop;

	aas_numtrainpaths = 0;
	aas_trainpathloaded = true;
	for (ent = AAS_NextBSPEntity(0); ent; ent = AAS_NextBSPEntity(ent))
	{
		if (!AAS_ValueForBSPEpairKey(ent, "classname", classname, MAX_EPAIRKEY)) continue;
		if (strcmp(classname, "func_train")) continue;
		if (!AAS_ValueForBSPEpairKey(ent, "model", model, MAX_EPAIRKEY)) continue;
		modelnum = atoi(model+1);
		if (modelnum <= 0) continue;
		//a train that is triggered may stand still
		spawnflags = 0;
		AAS_IntForBSPEpairKey(ent, "spawnflags", &spawnflags);
		if (AAS_ValueForBSPEpairKey(ent, "targetname", target, MAX_EPAIRKEY) && !(spawnflags & 1)) continue;
		speed = 0;
		AAS_FloatForBSPEpairKey(ent, "speed", &speed);
		if (speed <= 0) speed = 100;
		AAS_BSPModelMinsMaxsOrigin(modelnum, angles, mins, maxs, NULL);
		VectorSubtract(maxs, mins, size);
		//follow the path corners until one comes round again
		if (!AAS_ValueForBSPEpairKey(ent, "target", target, MAX_EPAIRKEY)) continue;
		numcorners = 0;
		loopstart = -1;
		c = AAS_FindPathCorner(target);
		while (c && numcorners < MAX_TRAINCORNERS * 2)
		{
			for (i = 0; i < numcorners; i++)
			{
				if (corners[i] == c) break;
			} //end for
			if (i < numcorners)
			{
				loopstart = i;
				break;
			} //end if
			corners[numcorners++] = c;
			if (!AAS_ValueForBSPEpairKey(c, "target", target, MAX_EPAIRKEY)) break;
			c = AAS_FindPathCorner(target);
		} //end while
		//only trains going round a loop
		if (loopstart < 0 || numcorners - loopstart < 2 || numcorners - loopstart > MAX_TRAINCORNERS) continue;
		//the loop from its corner with the lowest entity number, so trains
		//on the same loop find each other
		rot = loopstart;
		for (i = loopstart; i < numcorners; i++)
		{
			if (corners[i] < corners[rot]) rot = i;
		} //end for
		Com_Memset(&loop, 0, sizeof(loop));
		loop.numcorners = numcorners - loopstart;
		for (i = 0; i < loop.numcorners; i++)
		{
			k = corners[loopstart + (rot - loopstart + i) % loop.numcorners];
			loop.cornerent[i] = k;
			AAS_VectorForBSPEpairKey(k, "origin", loop.corner[i]);
			AAS_FloatForBSPEpairKey(k, "wait", &loop.wait[i]);
			spawnflags = 0;
			AAS_IntForBSPEpairKey(k, "spawnflags", &spawnflags);
			loop.teleport[i] = spawnflags & 1;
		} //end for
		//path length and time once round
		loop.speed = speed;
		loop.length = 0;
		loop.looptime = 0;
		for (i = 0; i < loop.numcorners; i++)
		{
			loop.dist[i] = loop.length;
			j = (i + 1) % loop.numcorners;
			//the train jumps to a teleport corner
			if (!loop.teleport[j])
			{
				d = Distance(loop.corner[i], loop.corner[j]);
				loop.length += d;
				loop.looptime += d / speed;
			} //end if
			if (loop.wait[j] > 0) loop.looptime += loop.wait[j];
		} //end for
		loop.dist[loop.numcorners] = loop.length;
		VectorCopy(size, loop.size);
		//a path already found for this loop and size
		for (i = 0; i < aas_numtrainpaths; i++)
		{
			path = &aas_trainpaths[i];
			if (path->numcorners != loop.numcorners || path->speed != loop.speed) continue;
			if (!VectorCompare(path->size, loop.size)) continue;
			same = true;
			for (j = 0; j < loop.numcorners; j++)
			{
				if (path->cornerent[j] != loop.cornerent[j]) same = false;
			} //end for
			if (same) break;
		} //end for
		if (i >= aas_numtrainpaths)
		{
			if (aas_numtrainpaths >= MAX_TRAINPATHS) continue;
			aas_trainpaths[aas_numtrainpaths++] = loop;
		} //end if
		path = &aas_trainpaths[i];
		if (path->numtrains < MAX_PATHTRAINS) path->trainmodel[path->numtrains++] = modelnum;
	} //end for
} //end of the function AAS_InitTrainPaths

aas_trainpath_t *AAS_TrainPathForModel(int modelnum)
{
	int i, j;

	if (!aas_trainpathloaded) AAS_InitTrainPaths();
	for (i = 0; i < aas_numtrainpaths; i++)
	{
		for (j = 0; j < aas_trainpaths[i].numtrains; j++)
		{
			if (aas_trainpaths[i].trainmodel[j] == modelnum) return &aas_trainpaths[i];
		} //end for
	} //end for
	return NULL;
} //end of the function AAS_TrainPathForModel

void AAS_TrainPathPoint(aas_trainpath_t *path, float pos, vec3_t mins)
{
	int i, j;
	float frac;

	pos = fmod(pos, path->length);
	if (pos < 0) pos += path->length;
	for (i = 0; i < path->numcorners; i++)
	{
		if (pos < path->dist[i+1] || i == path->numcorners - 1) break;
	} //end for
	j = (i + 1) % path->numcorners;
	if (path->dist[i+1] - path->dist[i] > 0.1) frac = (pos - path->dist[i]) / (path->dist[i+1] - path->dist[i]);
	else frac = 0;
	if (frac > 1) frac = 1;
	mins[0] = path->corner[i][0] + frac * (path->corner[j][0] - path->corner[i][0]);
	mins[1] = path->corner[i][1] + frac * (path->corner[j][1] - path->corner[i][1]);
	mins[2] = path->corner[i][2] + frac * (path->corner[j][2] - path->corner[i][2]);
} //end of the function AAS_TrainPathPoint

float AAS_TrainPathPos(aas_trainpath_t *path, vec3_t mins, float guess)
{
	int i, j;
	float best, bestpos, len, t, d, off, bestoff;
	vec3_t dir, v, p;

	best = 999999;
	bestpos = 0;
	bestoff = 999999;
	for (i = 0; i < path->numcorners; i++)
	{
		j = (i + 1) % path->numcorners;
		if (path->teleport[j]) continue;
		VectorSubtract(path->corner[j], path->corner[i], dir);
		len = VectorNormalize(dir);
		VectorSubtract(mins, path->corner[i], v);
		t = DotProduct(v, dir);
		if (t < 0) t = 0;
		if (t > len) t = len;
		VectorMA(path->corner[i], t, dir, p);
		d = Distance(p, mins);
		//a train going to and fro is on two segments at once: the one
		//nearest the guessed path position
		off = 0;
		if (guess >= 0)
		{
			off = fabs(path->dist[i] + t - guess);
			if (off > 0.5 * path->length) off = path->length - off;
		} //end if
		if (d < best - 1 || (d < best + 1 && off < bestoff))
		{
			best = d;
			bestoff = off;
			bestpos = path->dist[i] + t;
		} //end if
	} //end for
	return bestpos;
} //end of the function AAS_TrainPathPos

float AAS_TrainPathTime(aas_trainpath_t *path, float from, float to)
{
	int i;
	float dist, t, d;

	//how far along the path from "from" to "to"
	dist = fmod(to - from, path->length);
	if (dist < 0) dist += path->length;
	t = dist / path->speed;
	//and the waits at the corners on the way
	for (i = 0; i < path->numcorners; i++)
	{
		if (path->wait[i] <= 0) continue;
		d = fmod(path->dist[i] - from, path->length);
		if (d < 0) d += path->length;
		if (d > 0 && d < dist) t += path->wait[i];
	} //end for
	return t;
} //end of the function AAS_TrainPathTime

//a player's origin in the way of the trains: in the space they sweep, or
//where a player's box would touch it (grow 16)
static int AAS_InTrainPath(aas_trainpath_t *path, vec3_t point, float grow)
{
	float pos;
	vec3_t mins;

	for (pos = 0; pos < path->length; pos += 8)
	{
		AAS_TrainPathPoint(path, pos, mins);
		if (point[0] < mins[0] - grow || point[0] > mins[0] + path->size[0] + grow) continue;
		if (point[1] < mins[1] - grow || point[1] > mins[1] + path->size[1] + grow) continue;
		if (point[2] < mins[2] - 32 || point[2] > mins[2] + path->size[2] + 24) continue;
		return true;
	} //end for
	return false;
} //end of the function AAS_InTrainPath

//a clear way on or off a train: over to above the end, then down to it
static int AAS_TrainStepClear(vec3_t start, vec3_t end, float maxhordist)
{
	vec3_t mid;
	aas_trace_t trace;

	VectorSubtract(end, start, mid);
	mid[2] = 0;
	if (VectorLength(mid) > maxhordist) return false;
	VectorCopy(end, mid);
	if (start[2] > mid[2]) mid[2] = start[2];
	trace = AAS_TraceClientBBox(start, mid, PRESENCE_NORMAL, -1);
	if (trace.startsolid || trace.fraction < 1) return false;
	trace = AAS_TraceClientBBox(mid, end, PRESENCE_NORMAL, -1);
	if (trace.startsolid || trace.fraction < 1) return false;
	return true;
} //end of the function AAS_TrainStepClear

//where a bot that misses the train falls: into lava or slime is no ride
static int AAS_TrainMissSafe(vec3_t point)
{
	int areanum;
	vec3_t end;
	aas_trace_t trace;

	VectorCopy(point, end);
	end[2] -= 4096;
	trace = AAS_TraceClientBBox(point, end, PRESENCE_NORMAL, -1);
	VectorCopy(trace.endpos, end);
	end[2] += 8;
	areanum = AAS_PointAreaNum(end);
	//nowhere to land that the AAS knows is no safer
	if (!areanum) return false;
	return !AAS_AreaLava(areanum) && !AAS_AreaSlime(areanum);
} //end of the function AAS_TrainMissSafe

//the top of a train with its mins at the given point, where a rider's origin is
static void AAS_TrainFacePoints(aas_trainpath_t *path, vec3_t mins, vec3_t *points, aas_plane_t *plane)
{
	float z;

	//2 under where the rider's origin is: over a train in a tunnel as high
	//as a rider (q2dm8) that is the top of the AAS space
	z = mins[2] + path->size[2] + 22;
	VectorSet(points[0], mins[0] + path->size[0], mins[1] + path->size[1], z);
	VectorSet(points[1], mins[0] + path->size[0], mins[1], z);
	VectorSet(points[2], mins[0], mins[1], z);
	VectorSet(points[3], mins[0], mins[1] + path->size[1], z);
	VectorSet(plane->normal, 0, 0, 1);
	plane->dist = z;
} //end of the function AAS_TrainFacePoints

#define TRAIN_SAMPLE		16
#define MAX_TRAINSAMPLES	4096

void AAS_Reachability_FuncTrain(void)
{
	int p, i, j, k, numsamples, n, numreach;
	float ridetime, waittime, besttime;
	vec3_t mins, top, facepoints[4], dir, wait;
	aas_plane_t plane;
	aas_trainpath_t *path;
	aas_lreachability_t *boarding, *b, *a, *lreach, *next;
	static aas_lreachability_t *offs[MAX_TRAINSAMPLES];
	static byte rideok[MAX_TRAINSAMPLES], cut[MAX_TRAINSAMPLES];

	AAS_InitTrainPaths();
	numreach = 0;
	for (p = 0; p < aas_numtrainpaths; p++)
	{
		path = &aas_trainpaths[p];
		numsamples = (int) (path->length / TRAIN_SAMPLE);
		if (numsamples > MAX_TRAINSAMPLES) numsamples = MAX_TRAINSAMPLES;
		if (path->length > 65535) continue;
		//a train comes by every looptime / numtrains
		waittime = 0.5 * path->looptime / path->numtrains;
		//where a rider fits on the train and where he can get off
		for (i = 0; i < numsamples; i++)
		{
			AAS_TrainPathPoint(path, i * TRAIN_SAMPLE, mins);
			VectorSet(top, mins[0] + 0.5 * path->size[0], mins[1] + 0.5 * path->size[1], mins[2] + path->size[2] + 22);
			n = AAS_PointAreaNum(top);
			rideok[i] = n && (AAS_AreaPresenceType(n) & PRESENCE_NORMAL);
			offs[i] = NULL;
			if (!rideok[i]) continue;
			AAS_TrainFacePoints(path, mins, facepoints, &plane);
			//never get off into the train's way: onto the track, not to its
			//side (where the end is, 16 over the edge in the AAS)
			for (a = AAS_FindFaceReachabilities(facepoints, 4, &plane, false); a; a = next)
			{
				next = a->next;
				if (AAS_InTrainPath(path, aasworld.areas[a->areanum].center, 0) ||
						!AAS_TrainStepClear(a->start, a->end, 96) || !AAS_TrainMissSafe(a->start))
				{
					AAS_FreeReachability(a);
					continue;
				} //end if
				a->next = offs[i];
				offs[i] = a;
			} //end for
		} //end for
		//the train jumps to a teleport corner and leaves its rider behind
		for (i = 0; i < numsamples; i++)
		{
			cut[i] = false;
			for (j = 0; j < path->numcorners; j++)
			{
				if (!path->teleport[j]) continue;
				if (path->dist[j] > (i - 1) * TRAIN_SAMPLE && path->dist[j] <= i * TRAIN_SAMPLE) cut[i] = true;
			} //end for
		} //end for
		//from where the bots get on
		for (i = 0; i < numsamples; i++)
		{
			if (!rideok[i]) continue;
			AAS_TrainPathPoint(path, i * TRAIN_SAMPLE, mins);
			AAS_TrainFacePoints(path, mins, facepoints, &plane);
			boarding = AAS_FindFaceReachabilities(facepoints, 4, &plane, true);
			for (b = boarding; b; b = next)
			{
				next = b->next;
				//never wait in the train's way, and get on the train close by
				if (AAS_InTrainPath(path, b->start, 16)) continue;
				if (!AAS_TrainStepClear(b->start, b->end, 64)) continue;
				//a bot that misses the train falls where it is not
				if (!AAS_TrainMissSafe(b->end)) continue;
				//wait back from the edge of the area, as for a func_bobbing
				VectorSubtract(b->start, b->end, dir);
				dir[2] = 0;
				VectorNormalize(dir);
				for (k = 24; k > 0; k -= 8)
				{
					VectorMA(b->start, k, dir, wait);
					if (AAS_PointAreaNum(wait) == b->areanum && !AAS_InTrainPath(path, wait, 16)) break;
				} //end for
				if (k > 0) VectorCopy(wait, b->start);
				//ride on until the rider does not fit any more
				for (j = (i + 1) % numsamples; j != i && rideok[j] && !cut[j]; j = (j + 1) % numsamples)
				{
					for (a = offs[j]; a; a = a->next)
					{
						if (a->areanum == b->areanum) continue;
						ridetime = AAS_TrainPathTime(path, i * TRAIN_SAMPLE, j * TRAIN_SAMPLE);
						//the ride already known between these areas
						besttime = 999999;
						for (lreach = areareachability[b->areanum]; lreach; lreach = lreach->next)
						{
							if (lreach->traveltype != TRAVEL_FUNCTRAIN || lreach->areanum != a->areanum) continue;
							besttime = lreach->traveltime;
							break;
						} //end for
						if ((waittime + ridetime) * 100 + 100 >= besttime) continue;
						if (!lreach)
						{
							lreach = AAS_AllocReachability();
							if (!lreach) return;
							lreach->next = areareachability[b->areanum];
							areareachability[b->areanum] = lreach;
							numreach++;
						} //end if
						lreach->areanum = a->areanum;
						lreach->facenum = path->trainmodel[0];
						lreach->edgenum = ((i * TRAIN_SAMPLE) << 16) | (j * TRAIN_SAMPLE);
						VectorCopy(b->start, lreach->start);
						VectorCopy(a->end, lreach->end);
						lreach->traveltype = TRAVEL_FUNCTRAIN;
						lreach->traveltime = (waittime + ridetime) * 100 + 100;
					} //end for
				} //end for
			} //end for
			for (b = boarding; b; b = next)
			{
				next = b->next;
				AAS_FreeReachability(b);
			} //end for
		} //end for
		for (i = 0; i < numsamples; i++)
		{
			for (a = offs[i]; a; a = next)
			{
				next = a->next;
				AAS_FreeReachability(a);
			} //end for
		} //end for
	} //end for
	botimport.Print(PRT_MESSAGE, "%6d reach functrain (%d train paths)\n", numreach, aas_numtrainpaths);
} //end of the function AAS_Reachability_FuncTrain
//===========================================================================
// Q2's trigger_push gives whatever touches it the same velocity, every frame
// until it no longer touches it.  The bot steers on its way, with the 1 Q2
// accelerates with in the air although pm_airaccelerate is 0.
//===========================================================================
#define MAX_PUSHTRIGGERS			256
#define MAX_PUSHSTARTS				81		//a grid of 9 x 9
#define MAX_PUSHTRIES				12		//starts tried for a goal
#define PUSH_FLIGHTFRAMES			60		//of 0.1 seconds
#define PUSH_MAXFALLDELTA			100		//(delta - 30) / 2 is the damage
#define PUSH_DEADLYFALLDELTA		230		//for a flight into lava, or out of the level
#define PUSH_MAXTRAVELTIME			10000	//a route adds these up in 16 bits
#define PUSH_LANDINGDIST			256		//one landing for the ground within this
#define PUSH_STARTDIST				160		//starts a landing has to work from as well
#define PUSH_SAFESTEERING			0.85	//of the possible, for a landing to work
#define PUSH_KICKFRAME				3		//of the flight a hit throws the bot aside in
#define PUSH_KICKSPEED				120

typedef struct aas_pushtrigger_s
{
	vec3_t mins, maxs;						//a bot with its origin in here touches it
	vec3_t velocity;
} aas_pushtrigger_t;

typedef struct aas_pushstart_s
{
	vec3_t origin;
	int numframes;							//frames until the bot is down again
	float height[PUSH_FLIGHTFRAMES];		//height at the end of every frame
} aas_pushstart_t;

typedef struct aas_pushlanding_s
{
	int areanum;
	float steering;							//share of the possible steering it needs
	float falldelta;
	vec3_t start, end;
} aas_pushlanding_t;

static aas_pushtrigger_t pushtriggers[MAX_PUSHTRIGGERS];
static int numpushtriggers;
//===========================================================================
// returns the last trigger_push a bot at the given origin touches, or NULL
//
// Parameter:			-
// Returns:				-
// Changes Globals:		-
//===========================================================================
static aas_pushtrigger_t *AAS_TouchedPushTrigger(vec3_t origin)
{
	int i, j;

	for (i = numpushtriggers - 1; i >= 0; i--)
	{
		for (j = 0; j < 3; j++)
		{
			if (origin[j] < pushtriggers[i].mins[j] || origin[j] > pushtriggers[i].maxs[j]) break;
		} //end for
		if (j >= 3) return &pushtriggers[i];
	} //end for
	return NULL;
} //end of the function AAS_TouchedPushTrigger
//===========================================================================
// the steering of BotFinishTravel_JumpPad: towards the goal from the spot
// where the bot would come down to the goal's height without it
//
// Parameter:			-
// Returns:				-
// Changes Globals:		-
//===========================================================================
static void AAS_PushSteering(vec3_t origin, vec3_t velocity, vec3_t goal, vec3_t cmdmove)
{
	int i;
	float dist;
	vec3_t org, vel;

	VectorCopy(origin, org);
	VectorScale(velocity, 0.1, vel);
	for (i = 0; i < 50; i++)
	{
		vel[2] -= aassettings.phys_gravity * 0.01;
		//if going down and next position would be below the goal
		if (vel[2] < 0 && org[2] + vel[2] < goal[2])
		{
			VectorMA(org, (goal[2] - org[2]) / vel[2], vel, org);
			VectorSubtract(goal, org, cmdmove);
			dist = VectorNormalize(cmdmove);
			if (dist > 32) dist = 32;
			VectorScale(cmdmove, 13 * dist, cmdmove);
			return;
		} //end if
		VectorAdd(org, vel, org);
	} //end for
	VectorSubtract(goal, origin, cmdmove);
	cmdmove[2] = 0;
	VectorNormalize(cmdmove);
	VectorScale(cmdmove, 400, cmdmove);
} //end of the function AAS_PushSteering
//===========================================================================
// predicts the flight of a bot that a trigger_push throws up at the start
// and that steers towards the goal.  A bot thinks every 0.1 seconds, and the
// game moves it twice in that time.  It is still on most trigger_push then,
// and gets the whole push again
//
// Parameter:			end			: where the bot comes down
//						falldelta	: how hard, as P_FallingDamage has it.  Set as
//									  well when the bot is not to come down there
//						kick		: the velocity a hit adds on the way, or NULL
// Returns:				the area the bot comes down in, 0 if it doesn't
// Changes Globals:		-
//===========================================================================
static int AAS_PushFlight(vec3_t start, vec3_t goal, vec3_t end, float *falldelta, vec3_t kick)
{
	int i, landed, areanum;
	vec3_t org, vel, cmdmove;
	aas_pushtrigger_t *push;
	aas_clientmove_t move;

	*falldelta = 0;
	VectorCopy(start, org);
	VectorClear(vel);
	for (i = 0; i < PUSH_FLIGHTFRAMES * 2; i++)
	{
		push = AAS_TouchedPushTrigger(org);
		if (push)
		{
			//down on a trigger_push, it throws the bot up again.  It also does
			//that a little beside its areas, which nobody gets to this way
			if (i && vel[2] <= 0)
			{
				VectorCopy(org, end);
				areanum = AAS_PointAreaNum(org);
				return AAS_AreaJumpPad(areanum) ? areanum : 0;
			} //end if
			VectorCopy(push->velocity, vel);
		} //end if
		if (kick && i == PUSH_KICKFRAME * 2) VectorAdd(vel, kick, vel);
		if (!(i & 1)) AAS_PushSteering(org, vel, goal, cmdmove);
		//the prediction starts that much higher
		org[2] -= 0.25;
		if (!AAS_PredictClientMovement(&move, -1, org, PRESENCE_NORMAL, false,
									vel, cmdmove, 1, 1, 0.05f,
									SE_HITGROUND|SE_ENTERWATER|SE_ENTERSLIME|
									SE_ENTERLAVA|SE_TOUCHTELEPORTER, 0, false)) return 0;
		if (move.stopevent & (SE_ENTERSLIME|SE_ENTERLAVA)) *falldelta = PUSH_DEADLYFALLDELTA;
		if (move.stopevent & (SE_ENTERWATER|SE_ENTERSLIME|SE_ENTERLAVA)) return 0;
		VectorCopy(move.endpos, end);
		if (move.stopevent & SE_TOUCHTELEPORTER) return move.endarea;
		//on its way up the bot can also be that close to the ground
		landed = (move.stopevent & SE_HITGROUND) && move.velocity[2] <= 0;
		if (landed) *falldelta = vel[2] * vel[2] * 0.0001;
		VectorCopy(move.endpos, org);
		VectorCopy(move.velocity, vel);
		if (landed)
		{
			areanum = AAS_PointAreaNum(org);
			if (AAS_TouchedPushTrigger(org))
			{
				//the push also takes away the fall
				*falldelta = 0;
				return AAS_AreaJumpPad(areanum) ? areanum : 0;
			} //end if
			if (areanum) return areanum;
			org[2] += 0.5;
			return AAS_PointAreaNum(org);
		} //end if
	} //end for
	return 0;
} //end of the function AAS_PushFlight
//===========================================================================
// the spots to test flights of a trigger_push from: a grid over all of where a
// bot touches it.  In the pit of dark011 there are some of 1024 units, below
// walkways that only a bot next to them gets on
//
// Parameter:			areas		: areas the trigger_push is in
// Returns:				number of starts
// Changes Globals:		-
//===========================================================================
static int AAS_PushStarts(aas_link_t *areas, vec3_t absmins, vec3_t absmaxs, aas_pushstart_t *starts)
{
	int i, j, k, num[2], numstarts, areanum;
	float vel;
	vec3_t top, bottom, org;
	aas_trace_t trace;
	aas_link_t *link;
	aas_pushtrigger_t *push;
	aas_pushstart_t *start;

	for (i = 0; i < 2; i++)
	{
		num[i] = 3 + (int) ((absmaxs[i] - absmins[i]) / 128);
		if (num[i] > 9) num[i] = 9;
	} //end for
	numstarts = 0;
	for (i = 0; i < num[0]; i++)
	{
		for (j = 0; j < num[1]; j++)
		{
			//from 12 units before one side to 12 units past the other
			top[0] = absmins[0] - 12 + i * (absmaxs[0] - absmins[0] + 24) / (num[0] - 1);
			top[1] = absmins[1] - 12 + j * (absmaxs[1] - absmins[1] + 24) / (num[1] - 1);
			top[2] = (absmins[2] + absmaxs[2]) * 0.5;
			VectorCopy(top, bottom);
			bottom[2] = absmins[2] - 24;
			top[2] += 64;
			//down to the ground it is on, a trigger_push in the air has none
			trace = AAS_TraceClientBBox(top, bottom, PRESENCE_CROUCH, -1);
			if (trace.startsolid || trace.fraction >= 1) bottom[2] = (absmins[2] + absmaxs[2]) * 0.5;
			else VectorCopy(trace.endpos, bottom);
			bottom[2] += 0.125;
			//
			push = AAS_TouchedPushTrigger(bottom);
			if (!push) continue;
			areanum = AAS_PointAreaNum(bottom);
			for (link = areas; link; link = link->next_area)
			{
				if (link->areanum == areanum && AAS_AreaJumpPad(areanum)) break;
			} //end for
			if (!link) continue;
			//
			start = &starts[numstarts++];
			VectorCopy(bottom, start->origin);
			VectorCopy(bottom, org);
			vel = 0;
			for (k = 0; k < PUSH_FLIGHTFRAMES * 2; k++)
			{
				push = AAS_TouchedPushTrigger(org);
				if (push && (!k || vel > 0)) vel = push->velocity[2];
				vel -= aassettings.phys_gravity * 0.05;
				org[2] += vel * 0.05;
				start->height[k/2] = org[2];
				if (vel < 0 && org[2] < bottom[2]) break;
			} //end for
			start->numframes = k / 2;
		} //end for
	} //end for
	return numstarts;
} //end of the function AAS_PushStarts
//===========================================================================
// marks the areas a bot can walk to from an area that a trigger_push reaches
// as well: they need no flight of their own
//
// Parameter:			landings	: number of the landing per area, 0 without one
//						covered		: the marks
// Returns:				-
// Changes Globals:		-
//===========================================================================
static void AAS_CoverPushLandings(int areanum, vec3_t origin, int *landings, byte *covered, int *stack)
{
	int num;
	vec3_t dir;
	aas_lreachability_t *lreach;

	covered[areanum] = true;
	num = 0;
	stack[num++] = areanum;
	while(num > 0)
	{
		areanum = stack[--num];
		for (lreach = areareachability[areanum]; lreach; lreach = lreach->next)
		{
			if ((lreach->traveltype & TRAVELTYPE_MASK) != TRAVEL_WALK &&
				(lreach->traveltype & TRAVELTYPE_MASK) != TRAVEL_CROUCH) continue;
			if (!landings[lreach->areanum] || covered[lreach->areanum]) continue;
			VectorSubtract(aasworld.areas[lreach->areanum].center, origin, dir);
			dir[2] = 0;
			if (VectorLength(dir) > PUSH_LANDINGDIST) continue;
			covered[lreach->areanum] = true;
			stack[num++] = lreach->areanum;
		} //end for
	} //end while
} //end of the function AAS_CoverPushLandings
//===========================================================================
//
// Parameter:			-
// Returns:				-
// Changes Globals:		-
//===========================================================================
static int AAS_ComparePushLandings(const void *a, const void *b)
{
	float s1 = ((const aas_pushlanding_t *) a)->steering;
	float s2 = ((const aas_pushlanding_t *) b)->steering;

	return (s1 > s2) - (s1 < s2);
} //end of the function AAS_ComparePushLandings
//===========================================================================
// returns the area a steered flight ends in, 0 if that is of no use
//
// Parameter:			-
// Returns:				-
// Changes Globals:		-
//===========================================================================
static int AAS_PushLandingArea(aas_link_t *areas, vec3_t start, vec3_t goal, vec3_t end, float *falldelta)
{
	int areanum;
	aas_link_t *link;

	areanum = AAS_PushFlight(start, goal, end, falldelta, NULL);
	if (*falldelta > PUSH_MAXFALLDELTA) return 0;
	//never back to an area of the same trigger_push
	for (link = areas; link; link = link->next_area)
	{
		if (link->areanum == areanum && AAS_AreaJumpPad(areanum)) return 0;
	} //end for
	return areanum;
} //end of the function AAS_PushLandingArea
//===========================================================================
// the time to get to a landing.  The flight is from the start that needs the
// least steering, but a bot is thrown up from wherever it gets onto the
// trigger_push, and there are others who shoot at it.  Starts it does not work
// from cost another try each, and any start the time that the health lost on
// the way down is worth: next to a platform of bfgarena2 there is nothing for
// 1000 units, and then the end of the level
//
// Parameter:			-
// Returns:				-
// Changes Globals:		-
//===========================================================================
static int AAS_PushTravelTime(aas_pushstart_t *starts, int numstarts, aas_pushlanding_t *landing)
{
	int i, numtries, numhits, losses, traveltime;
	float falldelta;
	vec3_t end, dir, kick;

	//not with the last bit of it: no bot is quite where the prediction has it
	aassettings.phys_airaccelerate = PUSH_SAFESTEERING;
	numtries = numhits = losses = 0;
	for (i = 0; i < numstarts; i++)
	{
		if (fabs(starts[i].origin[0] - landing->start[0]) > PUSH_STARTDIST ||
			fabs(starts[i].origin[1] - landing->start[1]) > PUSH_STARTDIST) continue;
		numtries++;
		//every start gets it from another side
		VectorSet(kick, (i & 1) ? PUSH_KICKSPEED : -PUSH_KICKSPEED, 0, 0);
		if (i & 2) VectorSet(kick, 0, kick[0], 0);
		if (AAS_PushFlight(starts[i].origin, landing->end, end, &falldelta, kick))
		{
			//on something in the way, or next to it
			VectorSubtract(end, landing->end, dir);
			dir[2] = 0;
			if (end[2] > landing->end[2] - aassettings.phys_maxbarrier &&
				VectorLength(dir) < PUSH_LANDINGDIST) numhits++;
		} //end if
		losses += AAS_FallTime(falldelta);
	} //end for
	aassettings.phys_airaccelerate = 1;
	if (!numhits) numhits = 1;
	traveltime = (aassettings.rs_aircontrolledjumppad * numtries + losses) / numhits;
	return traveltime < PUSH_MAXTRAVELTIME ? traveltime : PUSH_MAXTRAVELTIME;
} //end of the function AAS_PushTravelTime
//===========================================================================
// tests flights of a trigger_push towards a goal, from the starts that need
// the least steering, and keeps where they come down
//
// Parameter:			landings	: number of the landing per area, 0 without one
// Returns:				the number of landings
// Changes Globals:		-
//===========================================================================
static int AAS_TestPushGoal(aas_link_t *areas, aas_pushstart_t *starts, int numstarts, vec3_t velocity,
							vec3_t goal, int goalareanum, int *landings,
							aas_pushlanding_t *landinglist, int numlandings)
{
	int i, k, n, areanum, numtries, tries[MAX_PUSHTRIES];
	float time, dist, reach, speed, falldelta, steering[MAX_PUSHTRIES];
	float *start;
	vec3_t dir, end, end2;
	aas_pushlanding_t *landing;

	speed = sqrt(velocity[0] * velocity[0] + velocity[1] * velocity[1]);
	numtries = 0;
	for (i = 0; i < numstarts; i++)
	{
		//never further down
		if (goal[2] < starts[i].origin[2] - 1) continue;
		//the time until the bot is down at that height
		for (n = starts[i].numframes - 1; n >= 0; n--)
		{
			if (starts[i].height[n] >= goal[2]) break;
		} //end for
		if (n < 0) continue;
		time = (n + 1.5) * 0.1;
		//how far it gets by steering
		reach = aassettings.phys_maxwalkvelocity * (time > 1 ? time - 0.5 : 0.5 * time * time);
		VectorSubtract(goal, starts[i].origin, dir);
		VectorMA(dir, -time, velocity, dir);
		dir[2] = 0;
		dist = VectorLength(dir);
		//a wall can take the horizontal velocity of the push away
		if (dist > reach + speed * time) continue;
		dist /= reach;
		//
		if (numtries >= MAX_PUSHTRIES && dist >= steering[numtries-1]) continue;
		if (numtries < MAX_PUSHTRIES) numtries++;
		for (k = numtries - 1; k > 0 && steering[k-1] > dist; k--)
		{
			steering[k] = steering[k-1];
			tries[k] = tries[k-1];
		} //end for
		steering[k] = dist;
		tries[k] = i;
	} //end for
	for (i = 0; i < numtries; i++)
	{
		if (landings[goalareanum] && steering[i] >= landinglist[landings[goalareanum]-1].steering) break;
		start = starts[tries[i]].origin;
		areanum = AAS_PushLandingArea(areas, start, goal, end, &falldelta);
		if (!areanum) continue;
		if (areanum == goalareanum) VectorCopy(goal, end);
		else
		{
			//somewhere else, and there again if the bot steers for that spot?
			if (landings[areanum]) continue;
			if (AAS_PushLandingArea(areas, start, end, end2, &falldelta) != areanum) continue;
		} //end else
		if (!landings[areanum]) landings[areanum] = ++numlandings;
		landing = &landinglist[landings[areanum]-1];
		landing->areanum = areanum;
		landing->steering = steering[i];
		landing->falldelta = falldelta;
		VectorCopy(start, landing->start);
		VectorCopy(end, landing->end);
	} //end for
	return numlandings;
} //end of the function AAS_TestPushGoal
//===========================================================================
// creates jump pad reachabilities to the ground a bot gets on if it steers
//
// Parameter:			areas		: areas the trigger_push is in
// Returns:				false if there are no reachabilities left
// Changes Globals:		-
//===========================================================================
static int AAS_Reachability_SteeredJumpPad(int ent, aas_link_t *areas, vec3_t absmins, vec3_t absmaxs, vec3_t velocity)
{
	int i, j, area2num, face2num, numstarts, numlandings, *landings, *stack, traveltime, left;
	byte *covered;
	float dist, airaccelerate;
	vec3_t facecenter, origin, dir, goal, point;
	aas_area_t *area2;
	aas_plane_t *plane;
	aas_link_t *link;
	aas_lreachability_t *lreach;
	aas_pushstart_t *starts;
	aas_pushlanding_t *landing, *landinglist;

	starts = (aas_pushstart_t *) GetClearedMemory(MAX_PUSHSTARTS * sizeof(aas_pushstart_t));
	landinglist = (aas_pushlanding_t *) GetClearedMemory(aasworld.numareas * sizeof(aas_pushlanding_t));
	landings = (int *) GetClearedMemory(aasworld.numareas * sizeof(int));
	stack = (int *) GetClearedMemory(aasworld.numareas * sizeof(int));
	covered = (byte *) GetClearedMemory(aasworld.numareas * sizeof(byte));
	//
	airaccelerate = aassettings.phys_airaccelerate;
	aassettings.phys_airaccelerate = 1;
	numstarts = AAS_PushStarts(areas, absmins, absmaxs, starts);
	VectorAdd(absmins, absmaxs, origin);
	VectorScale(origin, 0.5, origin);
	numlandings = 0;
	for (area2num = 1; numstarts && area2num < aasworld.numareas; area2num++)
	{
		if (!AAS_AreaGrounded(area2num)) continue;
		//
		area2 = &aasworld.areas[area2num];
		for (i = 0; i < area2->numfaces; i++)
		{
			face2num = aasworld.faceindex[area2->firstface + i];
			//if it is not a ground face
			if (!(aasworld.faces[abs(face2num)].faceflags & FACE_GROUND)) continue;
			//get the center of the face
			AAS_FaceCenter(face2num, facecenter);
			numlandings = AAS_TestPushGoal(areas, starts, numstarts, velocity, facecenter, area2num,
											landings, landinglist, numlandings);
			//the spot of a large floor that is closest
			plane = &aasworld.planes[aasworld.faces[abs(face2num)].planenum];
			VectorSubtract(origin, facecenter, dir);
			dir[2] = 0;
			dist = VectorNormalize(dir);
			VectorCopy(facecenter, goal);
			for (j = 32; j < dist; j += 16)
			{
				VectorMA(facecenter, j, dir, point);
				point[2] = (plane->dist - plane->normal[0] * point[0] - plane->normal[1] * point[1]) / plane->normal[2] + 1;
				if (AAS_PointAreaNum(point) != area2num) break;
				VectorMA(facecenter, j - 16, dir, goal);
				goal[2] = (plane->dist - plane->normal[0] * goal[0] - plane->normal[1] * goal[1]) / plane->normal[2];
			} //end for
			if (j <= 48) continue;
			numlandings = AAS_TestPushGoal(areas, starts, numstarts, velocity, goal, area2num,
											landings, landinglist, numlandings);
		} //end for
	} //end for
	//
	qsort(landinglist, numlandings, sizeof(aas_pushlanding_t), AAS_ComparePushLandings);
	left = true;
	for (i = 0; i < numlandings && left; i++)
	{
		landing = &landinglist[i];
		if (covered[landing->areanum]) continue;
		AAS_CoverPushLandings(landing->areanum, landing->end, landings, covered, stack);
		traveltime = AAS_PushTravelTime(starts, numstarts, landing);
		for (link = areas; link; link = link->next_area)
		{
			if (!AAS_AreaJumpPad(link->areanum)) continue;
			if (AAS_ReachabilityExists(link->areanum, landing->areanum)) continue;
			lreach = AAS_AllocReachability();
			if (!lreach)
			{
				left = false;
				break;
			} //end if
			lreach->areanum = landing->areanum;
			//NOTE: the facenum is the Z velocity
			lreach->facenum = velocity[2];
			//NOTE: the edgenum is the horizontal velocity
			lreach->edgenum = sqrt(velocity[0] * velocity[0] + velocity[1] * velocity[1]);
			VectorCopy(landing->start, lreach->start);
			VectorCopy(landing->end, lreach->end);
			lreach->traveltype = TRAVEL_JUMPPAD;
			lreach->traveltype |= AAS_TravelFlagsForTeam(ent);
			lreach->traveltime = traveltime;
			lreach->next = areareachability[link->areanum];
			areareachability[link->areanum] = lreach;
			//
			reach_jumppad++;
		} //end for
	} //end for
	aassettings.phys_airaccelerate = airaccelerate;
	FreeMemory(covered);
	FreeMemory(stack);
	FreeMemory(landings);
	FreeMemory(landinglist);
	FreeMemory(starts);
	return left;
} //end of the function AAS_Reachability_SteeredJumpPad
//===========================================================================
//
// Parameter:			-
// Returns:				-
// Changes Globals:		-
//===========================================================================
void AAS_Reachability_JumpPad(void)
{
	int i, area2num, ent, linked, bot_visualizejumppads;
	//int modelnum, ent2;
	//float dist, time, height, gravity, forward;
	//float hordist;
	aas_lreachability_t *lreach;
	vec3_t areastart, cmdmove;
	vec3_t velocity, movevelocity, absmins, absmaxs, mins, maxs;
	//vec3_t origin, ent2origin, angles, teststart;
	aas_clientmove_t move;
	//aas_trace_t trace;
	aas_link_t *areas, *link;
	//char target[MAX_EPAIRKEY], targetname[MAX_EPAIRKEY], model[MAX_EPAIRKEY];
	char classname[MAX_EPAIRKEY];

#ifdef BSPC
	bot_visualizejumppads = 0;
#else
	bot_visualizejumppads = LibVarValue("bot_visualizejumppads", "0");
#endif
	//all of them first: on its way a bot can get into the next one
	AAS_PresenceTypeBoundingBox(PRESENCE_NORMAL, mins, maxs);
	numpushtriggers = 0;
	for (ent = AAS_NextBSPEntity(0); ent && numpushtriggers < MAX_PUSHTRIGGERS; ent = AAS_NextBSPEntity(ent))
	{
		if (!AAS_ValueForBSPEpairKey(ent, "classname", classname, MAX_EPAIRKEY)) continue;
		if (strcmp(classname, "trigger_push")) continue;
		if (!AAS_GetJumpPadInfo(ent, areastart, absmins, absmaxs, velocity)) continue;
		VectorSubtract(absmins, maxs, pushtriggers[numpushtriggers].mins);
		VectorSubtract(absmaxs, mins, pushtriggers[numpushtriggers].maxs);
		VectorCopy(velocity, pushtriggers[numpushtriggers].velocity);
		numpushtriggers++;
	} //end for
	//
	for (ent = AAS_NextBSPEntity(0); ent; ent = AAS_NextBSPEntity(ent))
	{
		if (!AAS_ValueForBSPEpairKey(ent, "classname", classname, MAX_EPAIRKEY)) continue;
		if (strcmp(classname, "trigger_push")) continue;
		//
		if (!AAS_GetJumpPadInfo(ent, areastart, absmins, absmaxs, velocity)) continue;
		/*
		//
		AAS_FloatForBSPEpairKey(ent, "speed", &speed);
		if (!speed) speed = 1000;
//		AAS_VectorForBSPEpairKey(ent, "angles", angles);
//		AAS_SetMovedir(angles, velocity);
//		VectorScale(velocity, speed, velocity);
		VectorClear(angles);
		//get the mins, maxs and origin of the model
		AAS_ValueForBSPEpairKey(ent, "model", model, MAX_EPAIRKEY);
		if (model[0]) modelnum = atoi(model+1);
		else modelnum = 0;
		AAS_BSPModelMinsMaxsOrigin(modelnum, angles, absmins, absmaxs, origin);
		VectorAdd(origin, absmins, absmins);
		VectorAdd(origin, absmaxs, absmaxs);
		//
#ifdef REACH_DEBUG
		botimport.Print(PRT_MESSAGE, "absmins = %f %f %f\n", absmins[0], absmins[1], absmins[2]);
		botimport.Print(PRT_MESSAGE, "absmaxs = %f %f %f\n", absmaxs[0], absmaxs[1], absmaxs[2]);
#endif REACH_DEBUG
		VectorAdd(absmins, absmaxs, origin);
		VectorScale (origin, 0.5, origin);

		//get the start areas
		VectorCopy(origin, teststart);
		teststart[2] += 64;
		trace = AAS_TraceClientBBox(teststart, origin, PRESENCE_CROUCH, -1);
		if (trace.startsolid)
		{
			botimport.Print(PRT_MESSAGE, "trigger_push start solid\n");
			VectorCopy(origin, areastart);
		} //end if
		else
		{
			VectorCopy(trace.endpos, areastart);
		} //end else
		areastart[2] += 0.125;
		//
		//AAS_DrawPermanentCross(origin, 4, 4);
		//get the target entity
		AAS_ValueForBSPEpairKey(ent, "target", target, MAX_EPAIRKEY);
		for (ent2 = AAS_NextBSPEntity(0); ent2; ent2 = AAS_NextBSPEntity(ent2))
		{
			if (!AAS_ValueForBSPEpairKey(ent2, "targetname", targetname, MAX_EPAIRKEY)) continue;
			if (!strcmp(targetname, target)) break;
		} //end for
		if (!ent2)
		{
			botimport.Print(PRT_MESSAGE, "trigger_push without target entity %s\n", target);
			continue;
		} //end if
		AAS_VectorForBSPEpairKey(ent2, "origin", ent2origin);
		//
		height = ent2origin[2] - origin[2];
		gravity = aassettings.sv_gravity;
		time = sqrt( height / ( 0.5 * gravity ) );
		if (!time)
		{
			botimport.Print(PRT_MESSAGE, "trigger_push without time\n");
			continue;
		} //end if
		// set s.origin2 to the push velocity
		VectorSubtract ( ent2origin, origin, velocity);
		dist = VectorNormalize( velocity);
		forward = dist / time;
		//FIXME: why multiply by 1.1
		forward *= 1.1;
		VectorScale(velocity, forward, velocity);
		velocity[2] = time * gravity;
		*/
		//get the areas the jump pad brush is in
		areas = AAS_LinkEntityClientBBox(absmins, absmaxs, -1, PRESENCE_CROUCH);
		/*
		for (link = areas; link; link = link->next_area)
		{
			if (link->areanum == 563)
			{
				ret = false;
			}
		}
        */
		for (link = areas; link; link = link->next_area)
		{
			if (AAS_AreaJumpPad(link->areanum)) break;
		} //end for
		if (!link)
		{
			botimport.Print(PRT_MESSAGE, "trigger_push not in any jump pad area\n");
			AAS_UnlinkFromAreas(areas);
			continue;
		} //end if
		//
		botimport.Print(PRT_MESSAGE, "found a trigger_push with velocity %f %f %f\n", velocity[0], velocity[1], velocity[2]);
		linked = false;
		//if there is a horizontal velocity check for a reachability without air control
		if (velocity[0] || velocity[1])
		{
			VectorCopy(velocity, movevelocity);
			VectorSet(cmdmove, 0, 0, 0);
			//VectorCopy(velocity, cmdmove);
			//cmdmove[2] = 0;
			Com_Memset(&move, 0, sizeof(aas_clientmove_t));
			area2num = 0;
			for (i = 0; i < 20; i++)
			{
				AAS_PredictClientMovement(&move, -1, areastart, PRESENCE_NORMAL, false,
										movevelocity, cmdmove, 0, 30, 0.1f,
										SE_HITGROUND|SE_ENTERWATER|SE_ENTERSLIME|
										SE_ENTERLAVA|SE_HITGROUNDDAMAGE|SE_TOUCHJUMPPAD|SE_TOUCHTELEPORTER, 0, bot_visualizejumppads);
				area2num = move.endarea;
				for (link = areas; link; link = link->next_area)
				{
					if (!AAS_AreaJumpPad(link->areanum)) continue;
					if (link->areanum == area2num) break;
				} //end if
				if (!link) break;
				VectorCopy(move.endpos, areastart);
				VectorCopy(move.velocity, movevelocity);
			} //end for
			if (area2num && i < 20)
			{
				for (link = areas; link; link = link->next_area)
				{
					if (!AAS_AreaJumpPad(link->areanum)) continue;
					if (AAS_ReachabilityExists(link->areanum, area2num)) continue;
					//create a rocket or bfg jump reachability from area1 to area2
					lreach = AAS_AllocReachability();
					if (!lreach)
					{
						AAS_UnlinkFromAreas(areas);
						return;
					} //end if
					lreach->areanum = area2num;
					//NOTE: the facenum is the Z velocity
					lreach->facenum = movevelocity[2];
					//NOTE: the edgenum is the horizontal velocity
					lreach->edgenum = sqrt(movevelocity[0] * movevelocity[0] + movevelocity[1] * movevelocity[1]);
					VectorCopy(areastart, lreach->start);
					VectorCopy(move.endpos, lreach->end);
					lreach->traveltype = TRAVEL_JUMPPAD;
					lreach->traveltype |= AAS_TravelFlagsForTeam(ent);
					lreach->traveltime = aassettings.rs_jumppad;
					lreach->next = areareachability[link->areanum];
					areareachability[link->areanum] = lreach;
					linked = true;
					//
					reach_jumppad++;
				} //end for
			} //end if
		} //end if
		//a strong horizontal push is made for one place, but it may not get
		//there without steering: against a wall it ends
		if (!linked || (fabs(velocity[0]) <= 100 && fabs(velocity[1]) <= 100))
		{
			if (velocity[2] > 0 && !AAS_Reachability_SteeredJumpPad(ent, areas, absmins, absmaxs, velocity))
			{
				AAS_UnlinkFromAreas(areas);
				return;
			} //end if
		} //end if
		AAS_UnlinkFromAreas(areas);
	} //end for
} //end of the function AAS_Reachability_JumpPad
//===========================================================================
// never point at ground faces
// always a higher and pretty far area
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
int AAS_Reachability_Grapple(int area1num, int area2num)
{
	int face2num, i, j, areanum, numareas, areas[20];
	float mingrappleangle, z, hordist;
	bsp_trace_t bsptrace;
	aas_trace_t trace;
	aas_face_t *face2;
	aas_area_t *area1, *area2;
	aas_lreachability_t *lreach;
	vec3_t areastart = {0, 0, 0}, facecenter, start, end, dir, down = {0, 0, -1};
	vec_t *v;

	//only grapple when on the ground or swimming
	if (!AAS_AreaGrounded(area1num) && !AAS_AreaSwim(area1num)) return false;
	//don't grapple from a crouch area
	if (!(AAS_AreaPresenceType(area1num) & PRESENCE_NORMAL)) return false;
	//NOTE: disabled area swim it doesn't work right
	if (AAS_AreaSwim(area1num)) return false;
	//
	area1 = &aasworld.areas[area1num];
	area2 = &aasworld.areas[area2num];
	//don't grapple towards way lower areas
	if (area2->maxs[2] < area1->mins[2]) return false;
	//
	VectorCopy(aasworld.areas[area1num].center, start);
	//if not a swim area
	if (!AAS_AreaSwim(area1num))
	{
		if (!AAS_PointAreaNum(start)) Log_Write("area %d center %f %f %f in solid?\r\n", area1num,
								start[0], start[1], start[2]);
		VectorCopy(start, end);
		end[2] -= 1000;
		trace = AAS_TraceClientBBox(start, end, PRESENCE_CROUCH, -1);
		if (trace.startsolid) return false;
		VectorCopy(trace.endpos, areastart);
	} //end if
	else
	{
		if (!(AAS_PointContents(start) & (CONTENTS_LAVA|CONTENTS_SLIME|CONTENTS_WATER))) return false;
	} //end else
	//
	//start is now the start point
	//
	for (i = 0; i < area2->numfaces; i++)
	{
		face2num = aasworld.faceindex[area2->firstface + i];
		face2 = &aasworld.faces[abs(face2num)];
		//if it is not a solid face
		if (!(face2->faceflags & FACE_SOLID)) continue;
		//direction towards the first vertex of the face
		v = aasworld.vertexes[aasworld.edges[abs(aasworld.edgeindex[face2->firstedge])].v[0]];
		VectorSubtract(v, areastart, dir);
		//if the face plane is facing away
		if (DotProduct(aasworld.planes[face2->planenum].normal, dir) > 0) continue;
		//get the center of the face
		AAS_FaceCenter(face2num, facecenter);
		//only go higher up with the grapple
		if (facecenter[2] < areastart[2] + 64) continue;
		//only use vertical faces or downward facing faces
		if (DotProduct(aasworld.planes[face2->planenum].normal, down) < 0) continue;
		//direction towards the face center
		VectorSubtract(facecenter, areastart, dir);
		//
		z = dir[2];
		dir[2] = 0;
		hordist = VectorLength(dir);
		if (!hordist) continue;
		//if too far
		if (hordist > 2000) continue;
		//check the minimal angle of the movement
		mingrappleangle = 15; //15 degrees
		if (z / hordist < tan(2 * M_PI * mingrappleangle / 360)) continue;
		//
		VectorCopy(facecenter, start);
		VectorMA(facecenter, -500, aasworld.planes[face2->planenum].normal, end);
		//
		bsptrace = AAS_Trace(start, NULL, NULL, end, 0, CONTENTS_SOLID);
		//the grapple won't stick to the sky and the grapple point should be near the AAS wall
		if ((bsptrace.surface.flags & SURF_SKY) || (bsptrace.fraction * 500 > 32)) continue;
		//trace a full bounding box from the area center on the ground to
		//the center of the face
		VectorSubtract(facecenter, areastart, dir);
		VectorNormalize(dir);
		VectorMA(areastart, 4, dir, start);
		VectorCopy(bsptrace.endpos, end);
		trace = AAS_TraceClientBBox(start, end, PRESENCE_NORMAL, -1);
		VectorSubtract(trace.endpos, facecenter, dir);
		if (VectorLength(dir) > 24) continue;
		//
		VectorCopy(trace.endpos, start);
		VectorCopy(trace.endpos, end);
		end[2] -= AAS_FallDamageDistance();
		trace = AAS_TraceClientBBox(start, end, PRESENCE_NORMAL, -1);
		if (trace.fraction >= 1) continue;
		//area to end in
		areanum = AAS_PointAreaNum(trace.endpos);
		//if not in lava or slime
		if (aasworld.areasettings[areanum].contents & (AREACONTENTS_SLIME|AREACONTENTS_LAVA))
		{
			continue;
		} //end if
		//do not go the the source area
		if (areanum == area1num) continue;
		//don't create reachabilities if they already exist
		if (AAS_ReachabilityExists(area1num, areanum)) continue;
		//only end in areas we can stand
		if (!AAS_AreaGrounded(areanum)) continue;
		//never go through cluster portals!!
		numareas = AAS_TraceAreas(areastart, bsptrace.endpos, areas, NULL, 20);
		if (numareas >= 20) continue;
		for (j = 0; j < numareas; j++)
		{
			if (aasworld.areasettings[areas[j]].contents & AREACONTENTS_CLUSTERPORTAL) break;
		} //end for
		if (j < numareas) continue;
		//create a new reachability link
		lreach = AAS_AllocReachability();
		if (!lreach) return false;
		lreach->areanum = areanum;
		lreach->facenum = face2num;
		lreach->edgenum = 0;
		VectorCopy(areastart, lreach->start);
		//VectorCopy(facecenter, lreach->end);
		VectorCopy(bsptrace.endpos, lreach->end);
		lreach->traveltype = TRAVEL_GRAPPLEHOOK;
		VectorSubtract(lreach->end, lreach->start, dir);
		lreach->traveltime = aassettings.rs_startgrapple + VectorLength(dir) * 0.25;
		lreach->next = areareachability[area1num];
		areareachability[area1num] = lreach;
		//
		reach_grapple++;
	} //end for
	//
	return false;
} //end of the function AAS_Reachability_Grapple
//===========================================================================
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
void AAS_SetWeaponJumpAreaFlags(void)
{
	int ent, i;
	vec3_t mins = {-15, -15, -15}, maxs = {15, 15, 15};
	vec3_t origin;
	int areanum, weaponjumpareas, spawnflags;
	char classname[MAX_EPAIRKEY];

	weaponjumpareas = 0;
	for (ent = AAS_NextBSPEntity(0); ent; ent = AAS_NextBSPEntity(ent))
	{
		if (!AAS_ValueForBSPEpairKey(ent, "classname", classname, MAX_EPAIRKEY)) continue;
		//Q2: Gladiator's list (its be_aas_reach.c), with the mission pack items
		if (
			!strcmp(classname, "item_armor_body") ||
			!strcmp(classname, "item_armor_combat") ||
			!strcmp(classname, "item_power_screen") ||
			!strcmp(classname, "item_power_shield") ||
			!strcmp(classname, "weapon_grenadelauncher") ||
			!strcmp(classname, "weapon_rocketlauncher") ||
			!strcmp(classname, "weapon_hyperblaster") ||
			!strcmp(classname, "weapon_railgun") ||
			!strcmp(classname, "weapon_bfg") ||
			!strcmp(classname, "weapon_boomer") ||
			!strcmp(classname, "weapon_phalanx") ||
			!strcmp(classname, "item_quadfire") ||
			!strcmp(classname, "weapon_etf_rifle") ||
			!strcmp(classname, "weapon_proxlauncher") ||
			!strcmp(classname, "weapon_plasmabeam") ||
			!strcmp(classname, "weapon_chainfist") ||
			!strcmp(classname, "weapon_disintegrator") ||
			!strcmp(classname, "item_ir_goggles") ||
			!strcmp(classname, "item_double") ||
			!strcmp(classname, "item_compass") ||
			!strcmp(classname, "item_sphere_vengeance") ||
			!strcmp(classname, "item_sphere_hunter") ||
			!strcmp(classname, "item_sphere_defender") ||
			!strcmp(classname, "item_doppleganger") ||
			!strcmp(classname, "dm_tag_token") ||
			!strcmp(classname, "item_health_mega") ||
			!strcmp(classname, "item_quad") ||
			!strcmp(classname, "item_invulnerability"))
		{
			if (AAS_VectorForBSPEpairKey(ent, "origin", origin))
			{
				spawnflags = 0;
				AAS_IntForBSPEpairKey(ent, "spawnflags", &spawnflags);
				//if not a stationary item
				if (!(spawnflags & 1))
				{
					if (!AAS_DropToFloor(origin, mins, maxs))
					{
						botimport.Print(PRT_MESSAGE, "%s in solid at (%1.1f %1.1f %1.1f)\n",
														classname, origin[0], origin[1], origin[2]);
					} //end if
				} //end if
				//areanum = AAS_PointAreaNum(origin);
				areanum = AAS_BestReachableArea(origin, mins, maxs, origin);
				//the bot may rocket jump towards this area
				aasworld.areasettings[areanum].areaflags |= AREA_WEAPONJUMP;
				//
				//if (!AAS_AreaGrounded(areanum))
				//	botimport.Print(PRT_MESSAGE, "area not grounded\n");
				//
				weaponjumpareas++;
			} //end if
		} //end if
	} //end for
	for (i = 1; i < aasworld.numareas; i++)
	{
		if (aasworld.areasettings[i].contents & AREACONTENTS_JUMPPAD)
		{
			aasworld.areasettings[i].areaflags |= AREA_WEAPONJUMP;
			weaponjumpareas++;
		} //end if
	} //end for
	botimport.Print(PRT_MESSAGE, "%d weapon jump areas\n", weaponjumpareas);
} //end of the function AAS_SetWeaponJumpAreaFlags
//===========================================================================
// create a possible weapon jump reachability from area1 to area2
//
// check if there's a cool item in the second area
// check if area1 is lower than area2
// check if the bot can rocketjump from area1 to area2
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
int AAS_Reachability_WeaponJump(int area1num, int area2num)
{
	int face2num, i, k, n, ret, visualize;
	float speed, zvel, hordist, hvel, airaccelerate;
	aas_face_t *face2;
	aas_area_t *area1, *area2;
	aas_lreachability_t *lreach;
	vec3_t areastart, facecenter, start, end, dir, cmdmove, launch;// teststart;
	vec3_t velocity;
	aas_clientmove_t move;
	aas_trace_t trace;

	visualize = false;
//	if (area1num == 4436 && area2num == 4318)
//	{
//		visualize = true;
//	}
	if (!AAS_AreaGrounded(area1num) || AAS_AreaSwim(area1num)) return false;
	if (!AAS_AreaGrounded(area2num)) return false;
	//NOTE: only weapon jump towards areas with an interesting item in it??
	if (!(aasworld.areasettings[area2num].areaflags & AREA_WEAPONJUMP)) return false;
	//
	area1 = &aasworld.areas[area1num];
	area2 = &aasworld.areas[area2num];
	//don't weapon jump towards way lower areas
	if (area2->maxs[2] < area1->mins[2]) return false;
	//
	VectorCopy(aasworld.areas[area1num].center, start);
	//if not a swim area
	if (!AAS_PointAreaNum(start)) Log_Write("area %d center %f %f %f in solid?\r\n", area1num,
							start[0], start[1], start[2]);
	VectorCopy(start, end);
	end[2] -= 1000;
	trace = AAS_TraceClientBBox(start, end, PRESENCE_CROUCH, -1);
	if (trace.startsolid) return false;
	VectorCopy(trace.endpos, areastart);
	//
	//areastart is now the start point
	//
	for (i = 0; i < area2->numfaces; i++)
	{
		face2num = aasworld.faceindex[area2->firstface + i];
		face2 = &aasworld.faces[abs(face2num)];
		//if it is not a solid face
		if (!(face2->faceflags & FACE_GROUND)) continue;
		//get the center of the face
		AAS_FaceCenter(face2num, facecenter);
		//only go higher up with weapon jumps
		if (facecenter[2] < areastart[2] + 64) continue;
		//NOTE: set to 2 to allow bfg jump reachabilities
		for (n = 0; n < 1/*2*/; n++)
		{
			//get the rocket jump z velocity
			if (n) zvel = AAS_BFGJumpZVelocity(areastart);
			else zvel = AAS_RocketJumpZVelocity(areastart);
			//Q2: where the bot is when the rocket explodes, with that z velocity
			//(AAS_WeaponJumpZVelocity)
			VectorCopy(areastart, launch);
			launch[2] += 12.5;
			//get the horizontal speed for the jump, if it isn't possible to calculate this
			//speed (the jump is not possible) then there's no jump reachability created
			ret = AAS_HorizontalVelocityForJump(zvel, launch, facecenter, &speed);
			if (ret && speed < 300)
			{
				//direction towards the face center
				VectorSubtract(facecenter, launch, dir);
				dir[2] = 0;
				hordist = VectorNormalize(dir);
				//Q2: the bot jumps from a stand; the 50 ms it still stands give
				//it 150 at most towards the goal, and Q2's air control (as Q3's,
				//PM_Accelerate with 1 in the air) the rest, which the global
				//phys_airaccelerate 0 leaves out of the prediction
				hvel = aassettings.phys_walkaccelerate * 0.05 * aassettings.phys_maxwalkvelocity;
				if (hvel > speed) hvel = speed;
				airaccelerate = aassettings.phys_airaccelerate;
				aassettings.phys_airaccelerate = 1;
				//the bot steers its flight; try air speeds from the one the jump
				//needs on average up to the maximum
				for (k = 0; k < 3; k++)
				{
					VectorScale(dir, speed + k * (300 - speed) / 2, cmdmove);
					VectorScale(dir, hvel, velocity);
					velocity[2] = zvel;
					//
					AAS_PredictClientMovement(&move, -1, launch, PRESENCE_NORMAL, false,
												velocity, cmdmove, 30, 30, 0.1f,
												SE_ENTERWATER|SE_ENTERSLIME|
												SE_ENTERLAVA|SE_HITGROUNDDAMAGE|
												SE_TOUCHJUMPPAD|SE_HITGROUND|SE_HITGROUNDAREA, area2num, visualize);
					if (move.frames < 30 &&
							!(move.stopevent & (SE_ENTERSLIME|SE_ENTERLAVA|SE_HITGROUNDDAMAGE))
								&& (move.stopevent & (SE_HITGROUNDAREA|SE_TOUCHJUMPPAD))) break;
				} //end for
				aassettings.phys_airaccelerate = airaccelerate;
				{
					//if prediction time wasn't enough to fully predict the movement
					//don't enter slime or lava and don't fall from too high
					if (move.frames < 30 &&
							!(move.stopevent & (SE_ENTERSLIME|SE_ENTERLAVA|SE_HITGROUNDDAMAGE))
								&& (move.stopevent & (SE_HITGROUNDAREA|SE_TOUCHJUMPPAD)))
					{
						//create a rocket or bfg jump reachability from area1 to area2
						lreach = AAS_AllocReachability();
						if (!lreach) return false;
						lreach->areanum = area2num;
						lreach->facenum = 0;
						lreach->edgenum = 0;
						VectorCopy(areastart, lreach->start);
						VectorCopy(facecenter, lreach->end);
						if (n)
						{
							lreach->traveltype = TRAVEL_BFGJUMP;
							lreach->traveltime = aassettings.rs_bfgjump;
						} //end if
						else
						{
							lreach->traveltype = TRAVEL_ROCKETJUMP;
							lreach->traveltime = aassettings.rs_rocketjump;
						} //end else
						lreach->next = areareachability[area1num];
						areareachability[area1num] = lreach;
						//
						reach_rocketjump++;
						return true;
					} //end if
				} //end if
			} //end if
		} //end for
	} //end for
	//
	return false;
} //end of the function AAS_Reachability_WeaponJump
//===========================================================================
// calculates additional walk off ledge reachabilities for the given area
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
void AAS_Reachability_WalkOffLedge(int areanum)
{
	int i, j, k, l, m, n, p, areas[10], numareas;
	int face1num, face2num, face3num, edge1num, edge2num, edge3num;
	int otherareanum, gap, reachareanum, side;
	aas_area_t *area, *area2;
	aas_face_t *face1, *face2, *face3;
	aas_edge_t *edge;
	aas_plane_t *plane;
	vec_t *v1, *v2;
	float floorheight;
	vec3_t sharededgevec, mid, dir, testend, points[10], velocity;
	aas_clientmove_t move;
	aas_lreachability_t *lreach;
	aas_trace_t trace;

	if (!AAS_AreaGrounded(areanum) || AAS_AreaSwim(areanum)) return;
	//
	area = &aasworld.areas[areanum];
	//
	for (i = 0; i < area->numfaces; i++)
	{
		face1num = aasworld.faceindex[area->firstface + i];
		face1 = &aasworld.faces[abs(face1num)];
		//face 1 must be a ground face
		if (!(face1->faceflags & FACE_GROUND)) continue;
		//go through all the edges of this ground face
		for (k = 0; k < face1->numedges; k++)
		{
			edge1num = aasworld.edgeindex[face1->firstedge + k];
			//find another not ground face using this same edge
			for (j = 0; j < area->numfaces; j++)
			{
				face2num = aasworld.faceindex[area->firstface + j];
				face2 = &aasworld.faces[abs(face2num)];
				//face 2 may not be a ground face
				if (face2->faceflags & FACE_GROUND) continue;
				//compare all the edges
				for (l = 0; l < face2->numedges; l++)
				{
					edge2num = aasworld.edgeindex[face2->firstedge + l];
					if (abs(edge1num) == abs(edge2num))
					{
						//get the area at the other side of the face
						if (face2->frontarea == areanum) otherareanum = face2->backarea;
						else otherareanum = face2->frontarea;
						//
						area2 = &aasworld.areas[otherareanum];
						//if the other area is grounded!
						if (aasworld.areasettings[otherareanum].areaflags & AREA_GROUNDED)
						{
							//check for a possible gap
							gap = false;
							for (n = 0; n < area2->numfaces; n++)
							{
								face3num = aasworld.faceindex[area2->firstface + n];
								//may not be the shared face of the two areas
								if (abs(face3num) == abs(face2num)) continue;
								//
								face3 = &aasworld.faces[abs(face3num)];
								//find an edge shared by all three faces
								for (m = 0; m < face3->numedges; m++)
								{
									edge3num = aasworld.edgeindex[face3->firstedge + m];
									//but the edge should be shared by all three faces
									if (abs(edge3num) == abs(edge1num))
									{
										if (!(face3->faceflags & FACE_SOLID))
										{
											gap = true;
											break;
										} //end if
										//
										if (face3->faceflags & FACE_GROUND)
										{
											gap = false;
											break;
										} //end if
										//FIXME: there are more situations to be handled
										gap = true;
										break;
									} //end if
								} //end for
								if (m < face3->numedges) break;
							} //end for
							if (!gap) break;
						} //end if
						//check for a walk off ledge reachability
						edge = &aasworld.edges[abs(edge1num)];
						side = edge1num < 0;
						//
						v1 = aasworld.vertexes[edge->v[side]];
						v2 = aasworld.vertexes[edge->v[!side]];
						//
						plane = &aasworld.planes[face1->planenum];
						//get the points really into the areas
						VectorSubtract(v2, v1, sharededgevec);
						CrossProduct(plane->normal, sharededgevec, dir);
						VectorNormalize(dir);
						//
						VectorAdd(v1, v2, mid);
						VectorScale(mid, 0.5, mid);
						VectorMA(mid, 8, dir, mid);
						//
						VectorCopy(mid, testend);
						//Q2: down to the ground, on border that is 2700 units further
						testend[2] -= 8192;
						trace = AAS_TraceClientBBox(mid, testend, PRESENCE_CROUCH, -1);
						//
						if (trace.startsolid)
						{
							//Log_Write("area %d: trace.startsolid\r\n", areanum);
							break;
						} //end if
						reachareanum = AAS_PointAreaNum(trace.endpos);
						//into the trigger of a teleporter on the way down
						numareas = AAS_TraceAreas(mid, trace.endpos, areas, points, ARRAY_LEN(areas));
						for (p = 0; p < numareas; p++)
						{
							if (!AAS_AreaTeleporter(areas[p])) continue;
							reachareanum = areas[p];
							VectorCopy(points[p], trace.endpos);
							break;
						} //end for
						if (reachareanum == areanum)
						{
							//Log_Write("area %d: same area\r\n", areanum);
							break;
						} //end if
						if (AAS_ReachabilityExists(areanum, reachareanum))
						{
							//Log_Write("area %d: reachability already exists\r\n", areanum);
							break;
						} //end if
						if (!AAS_AreaGrounded(reachareanum) && !AAS_AreaSwim(reachareanum) &&
							!AAS_AreaTeleporter(reachareanum))
						{
							//Log_Write("area %d, reach area %d: not grounded and not swim\r\n", areanum, reachareanum);
							break;
						} //end if
						//
						if (aasworld.areasettings[reachareanum].contents & (AREACONTENTS_SLIME
																						| AREACONTENTS_LAVA))
						{
							//Log_Write("area %d, reach area %d: lava or slime\r\n", areanum, reachareanum);
							break;
						} //end if
						//the wall below can lean out, too steep to stand on: whoever walks
						//over the edge slides down.  Not where that ends in lava or in
						//nothing for somebody at full speed, as at bfgarena2's towers
						if (!AAS_AreaSwim(reachareanum) && !AAS_AreaTeleporter(reachareanum) &&
							AAS_AreaFloorHeight(reachareanum, trace.endpos, &floorheight) &&
							trace.endpos[2] - floorheight > aassettings.phys_maxstep)
						{
							VectorScale(dir, aassettings.phys_maxwalkvelocity, velocity);
							AAS_PredictClientMovement(&move, -1, mid, PRESENCE_NORMAL, false,
									velocity, vec3_origin, 0, 60, 0.1f,
									SE_HITGROUND|SE_ENTERWATER|SE_ENTERSLIME|
									SE_ENTERLAVA|SE_TOUCHTELEPORTER, 0, false);
							if (!move.stopevent || (move.stopevent & (SE_ENTERSLIME|SE_ENTERLAVA))) break;
						} //end if
						//if not going through a cluster portal
						if (AAS_AreaTeleporter(reachareanum) || trace.endpos[2] < mid[2] - 1000)
							VectorCopy(trace.endpos, testend);
						else testend[2] = mid[2] - 1000;
						numareas = AAS_TraceAreas(mid, testend, areas, NULL, ARRAY_LEN(areas));
						for (p = 0; p < numareas; p++)
							if (AAS_AreaClusterPortal(areas[p]))
								break;
						if (p < numareas)
							break;
						// if a maximum fall height is set and the bot would fall down further
						if (aassettings.rs_maxfallheight && fabs(mid[2] - trace.endpos[2]) > aassettings.rs_maxfallheight)
							break;
						if (AAS_DeadlyFall(reachareanum, mid[2] - trace.endpos[2])) break;
						//
						lreach = AAS_AllocReachability();
						if (!lreach) break;
						lreach->areanum = reachareanum;
						lreach->facenum = 0;
						lreach->edgenum = edge1num;
						VectorCopy(mid, lreach->start);
						VectorCopy(trace.endpos, lreach->end);
						lreach->traveltype = TRAVEL_WALKOFFLEDGE;
						lreach->traveltime = aassettings.rs_startwalkoffledge + fabs(mid[2] - trace.endpos[2]) * 50 / aassettings.phys_gravity;
						if (!AAS_AreaSwim(reachareanum) && !AAS_AreaJumpPad(reachareanum) &&
							!AAS_AreaTeleporter(reachareanum))
						{
							lreach->traveltime += AAS_FallTime(AAS_FallDelta(mid[2] - trace.endpos[2]));
						} //end if
						lreach->next = areareachability[areanum];
						areareachability[areanum] = lreach;
						//we've got another walk off ledge reachability
						reach_walkoffledge++;
					} //end if
				} //end for
			} //end for
		} //end for
	} //end for
} //end of the function AAS_Reachability_WalkOffLedge
//===========================================================================
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
void AAS_StoreReachability(void)
{
	int i;
	aas_areasettings_t *areasettings;
	aas_lreachability_t *lreach;
	aas_reachability_t *reach;

	if (aasworld.reachability) FreeMemory(aasworld.reachability);
	aasworld.reachability = (aas_reachability_t *) GetClearedMemory((numlreachabilities + 10) * sizeof(aas_reachability_t));
	aasworld.reachabilitysize = 1;
	for (i = 0; i < aasworld.numareas; i++)
	{
		areasettings = &aasworld.areasettings[i];
		areasettings->firstreachablearea = aasworld.reachabilitysize;
		areasettings->numreachableareas = 0;
		for (lreach = areareachability[i]; lreach; lreach = lreach->next)
		{
			reach = &aasworld.reachability[areasettings->firstreachablearea +
													areasettings->numreachableareas];
			reach->areanum = lreach->areanum;
			reach->facenum = lreach->facenum;
			reach->edgenum = lreach->edgenum;
			VectorCopy(lreach->start, reach->start);
			VectorCopy(lreach->end, reach->end);
			reach->traveltype = lreach->traveltype;
			reach->traveltime = lreach->traveltime;
			//
			areasettings->numreachableareas++;
		} //end for
		aasworld.reachabilitysize += areasettings->numreachableareas;
	} //end for
} //end of the function AAS_StoreReachability
//===========================================================================
//
// TRAVEL_WALK					100%	equal floor height + steps
// TRAVEL_CROUCH				100%
// TRAVEL_BARRIERJUMP			100%
// TRAVEL_JUMP					 80%
// TRAVEL_LADDER				100%	+ fall down from ladder + jump up to ladder
// TRAVEL_WALKOFFLEDGE			 90%	walk off very steep walls?
// TRAVEL_SWIM					100%
// TRAVEL_WATERJUMP				100%
// TRAVEL_TELEPORT				100%
// TRAVEL_ELEVATOR				100%
// TRAVEL_GRAPPLEHOOK			100%
// TRAVEL_DOUBLEJUMP			  0%
// TRAVEL_RAMPJUMP				  0%
// TRAVEL_STRAFEJUMP			  0%
// TRAVEL_ROCKETJUMP			100%	(currently limited towards areas with items)
// TRAVEL_BFGJUMP				  0%	(currently disabled)
// TRAVEL_JUMPPAD				100%
// TRAVEL_FUNCBOB				100%
//
// Parameter:			-
// Returns:				true if NOT finished
// Changes Globals:		-
//===========================================================================
int AAS_ContinueInitReachability(float time)
{
	int i, j, todo, start_time;
	static float framereachability, reachability_delay;
	static int lastpercentage;

	if (!aasworld.loaded) return false;
	//if reachability is calculated for all areas
	if (aasworld.numreachabilityareas >= aasworld.numareas + 2) return false;
	//if starting with area 1 (area 0 is a dummy)
	if (aasworld.numreachabilityareas == 1)
	{
		botimport.Print(PRT_MESSAGE, "calculating reachability...\n");
		lastpercentage = 0;
		framereachability = 2000;
		reachability_delay = 1000;
	} //end if
	//number of areas to calculate reachability for this cycle
	todo = aasworld.numreachabilityareas + (int) framereachability;
	start_time = Sys_MilliSeconds();
	//loop over the areas
	for (i = aasworld.numreachabilityareas; i < aasworld.numareas && i < todo; i++)
	{
		aasworld.numreachabilityareas++;
		//only create jumppad reachabilities from jumppad areas
		if (aasworld.areasettings[i].contents & AREACONTENTS_JUMPPAD)
		{
			continue;
		} //end if
		//loop over the areas
		for (j = 1; j < aasworld.numareas; j++)
		{
			if (i == j) continue;
			//never create reachabilities from teleporter or jumppad areas to regular areas
			if (aasworld.areasettings[i].contents & (AREACONTENTS_TELEPORTER|AREACONTENTS_JUMPPAD))
			{
				if (!(aasworld.areasettings[j].contents & (AREACONTENTS_TELEPORTER|AREACONTENTS_JUMPPAD)))
				{
					continue;
				} //end if
			} //end if
			//if there already is a reachability link from area i to j
			if (AAS_ReachabilityExists(i, j)) continue;
			//check for a swim reachability
			if (AAS_Reachability_Swim(i, j)) continue;
			//check for a simple walk on equal floor height reachability
			if (AAS_Reachability_EqualFloorHeight(i, j)) continue;
			//check for step, barrier, waterjump and walk off ledge reachabilities
			if (AAS_Reachability_Step_Barrier_WaterJump_WalkOffLedge(i, j)) continue;
			//check for ladder reachabilities
			if (AAS_Reachability_Ladder(i, j)) continue;
			//check for a jump reachability
			if (AAS_Reachability_Jump(i, j)) continue;
			//face-adjacent walk: catches adjacent grounded areas where
			//the edge-based checks above failed (Q2 BSP geometry)
			if (AAS_Reachability_WalkFaceAdjacent(i, j)) continue;
		} //end for
		//never create these reachabilities from teleporter or jumppad areas
		if (aasworld.areasettings[i].contents & (AREACONTENTS_TELEPORTER|AREACONTENTS_JUMPPAD))
		{
			continue;
		} //end if
		//loop over the areas
		for (j = 1; j < aasworld.numareas; j++)
		{
			if (i == j) continue;
			//
			if (AAS_ReachabilityExists(i, j)) continue;
			//check for a grapple hook reachability
			if (calcgrapplereach) AAS_Reachability_Grapple(i, j);
			//check for a weapon jump reachability
			AAS_Reachability_WeaponJump(i, j);
		} //end for
		//if the calculation took more time than the max reachability delay
		if (Sys_MilliSeconds() - start_time > (int) reachability_delay) break;
		//
		if (aasworld.numreachabilityareas * 1000 / aasworld.numareas > lastpercentage) break;
	} //end for
	//
	if (aasworld.numreachabilityareas == aasworld.numareas)
	{
		botimport.Print(PRT_MESSAGE, "\r%6.1f%%", (float) 100.0);
		botimport.Print(PRT_MESSAGE, "\nplease wait while storing reachability...\n");
		aasworld.numreachabilityareas++;
	} //end if
	//if this is the last step in the reachability calculations
	else if (aasworld.numreachabilityareas == aasworld.numareas + 1)
	{
		//create additional walk off ledge reachabilities for every area
		for (i = 1; i < aasworld.numareas; i++)
		{
			//only create jumppad reachabilities from jumppad areas, and only
			//teleports from teleporter areas
			if (aasworld.areasettings[i].contents & (AREACONTENTS_TELEPORTER|AREACONTENTS_JUMPPAD))
			{
				continue;
			} //end if
			AAS_Reachability_WalkOffLedge(i);
		} //end for
		//create jump pad reachabilities
		AAS_Reachability_JumpPad();
		//create teleporter reachabilities
		AAS_Reachability_Teleport();
		//create elevator (func_plat) reachabilities
		AAS_Reachability_Elevator();
		//create func_bobbing reachabilities
		AAS_Reachability_FuncBobbing();
		//Q2: create func_train rides
		AAS_Reachability_FuncTrain();
		//
#ifdef DEBUG
		botimport.Print(PRT_MESSAGE, "%6d reach swim\n", reach_swim);
		botimport.Print(PRT_MESSAGE, "%6d reach equal floor\n", reach_equalfloor);
		botimport.Print(PRT_MESSAGE, "%6d reach step\n", reach_step);
		botimport.Print(PRT_MESSAGE, "%6d reach barrier\n", reach_barrier);
		botimport.Print(PRT_MESSAGE, "%6d reach waterjump\n", reach_waterjump);
		botimport.Print(PRT_MESSAGE, "%6d reach walkoffledge\n", reach_walkoffledge);
		botimport.Print(PRT_MESSAGE, "%6d reach jump\n", reach_jump);
		botimport.Print(PRT_MESSAGE, "%6d reach ladder\n", reach_ladder);
		botimport.Print(PRT_MESSAGE, "%6d reach walk\n", reach_walk);
		botimport.Print(PRT_MESSAGE, "%6d reach teleport\n", reach_teleport);
		botimport.Print(PRT_MESSAGE, "%6d reach funcbob\n", reach_funcbob);
		botimport.Print(PRT_MESSAGE, "%6d reach elevator\n", reach_elevator);
		botimport.Print(PRT_MESSAGE, "%6d reach grapple\n", reach_grapple);
		botimport.Print(PRT_MESSAGE, "%6d reach rocketjump\n", reach_rocketjump);
		botimport.Print(PRT_MESSAGE, "%6d reach jumppad\n", reach_jumppad);
#endif
		//*/
		//store all the reachabilities
		AAS_StoreReachability();
		//free the reachability link heap
		AAS_ShutDownReachabilityHeap();
		//
		FreeMemory(areareachability);
		//
		aasworld.numreachabilityareas++;
		//
		botimport.Print(PRT_MESSAGE, "calculating clusters...\n");
	} //end if
	else
	{
		lastpercentage = aasworld.numreachabilityareas * 1000 / aasworld.numareas;
		botimport.Print(PRT_MESSAGE, "\r%6.1f%%", (float) lastpercentage / 10);
	} //end else
	//not yet finished
	return true;
} //end of the function AAS_ContinueInitReachability
//===========================================================================
//
// Parameter:				-
// Returns:					-
// Changes Globals:		-
//===========================================================================
void AAS_InitReachability(void)
{
	if (!aasworld.loaded) return;

	if (aasworld.reachabilitysize)
	{
#ifndef BSPC
		if (!((int)LibVarGetValue("forcereachability")))
		{
			aasworld.numreachabilityareas = aasworld.numareas + 2;
			return;
		} //end if
#else
		aasworld.numreachabilityareas = aasworld.numareas + 2;
		return;
#endif //BSPC
	} //end if
#ifndef BSPC
	calcgrapplereach = LibVarGetValue("grapplereach");
#endif
	aasworld.savefile = true;
	//start with area 1 because area zero is a dummy
	aasworld.numreachabilityareas = 1;
	////aasworld.numreachabilityareas = aasworld.numareas + 1;		//only calculate entity reachabilities
	//setup the heap with reachability links
	AAS_SetupReachabilityHeap();
	//allocate area reachability link array
	areareachability = (aas_lreachability_t **) GetClearedMemory(
									aasworld.numareas * sizeof(aas_lreachability_t *));
	//
	AAS_SetWeaponJumpAreaFlags();
} //end of the function AAS_InitReachable
