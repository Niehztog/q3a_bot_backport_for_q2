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
 * name:		be_aas_reach.h
 *
 * desc:		AAS
 *
 * $Archive: /source/code/botlib/be_aas_reach.h $
 *
 *****************************************************************************/

#ifdef AASINTERN
//initialize calculating the reachabilities
void AAS_InitReachability(void);
//continue calculating the reachabilities
int AAS_ContinueInitReachability(float time);
//
int AAS_BestReachableLinkArea(aas_link_t *areas);
#endif //AASINTERN

//Q2: a closed func_train path and the trains going round it
#ifndef MAX_TRAINPATHS
#define MAX_TRAINPATHS		16
#define MAX_TRAINCORNERS	64
#define MAX_PATHTRAINS		32

typedef struct aas_trainpath_s
{
	int numcorners;
	int cornerent[MAX_TRAINCORNERS];		//BSP entity of each path_corner
	vec3_t corner[MAX_TRAINCORNERS];		//train mins at each corner
	float dist[MAX_TRAINCORNERS+1];			//path position of each corner
	float wait[MAX_TRAINCORNERS];			//wait at each corner
	int teleport[MAX_TRAINCORNERS];			//the train jumps to the corner
	float length;							//path length once round
	float speed;							//train speed
	float looptime;							//seconds once round, waits included
	vec3_t size;							//train size
	int numtrains;
	int trainmodel[MAX_PATHTRAINS];			//model numbers of the trains
} aas_trainpath_t;
#endif //MAX_TRAINPATHS

//finds the func_train paths in the BSP entities
void AAS_InitTrainPaths(void);
//the path of the train with the given model, NULL if it is not ridden
aas_trainpath_t *AAS_TrainPathForModel(int modelnum);
//the train mins at the given path position
void AAS_TrainPathPoint(aas_trainpath_t *path, float pos, vec3_t mins);
//the path position of a train with its mins at the given point, of two on
//overlapping segments the one nearest the guess (-1: none)
float AAS_TrainPathPos(aas_trainpath_t *path, vec3_t mins, float guess);
//seconds a train takes from one path position to another
float AAS_TrainPathTime(aas_trainpath_t *path, float from, float to);
//returns true if the are has reachabilities to other areas
int AAS_AreaReachability(int areanum);
//returns the best reachable area and goal origin for a bounding box at the given origin
int AAS_BestReachableArea(vec3_t origin, vec3_t mins, vec3_t maxs, vec3_t goalorigin);
//returns the best jumppad area from which the bbox at origin is reachable
int AAS_BestReachableFromJumpPadArea(vec3_t origin, vec3_t mins, vec3_t maxs);
//Q2: true if the item can only be touched inside of a trigger_push that throws a player straight up
int AAS_InsidePushPad(vec3_t origin, vec3_t mins, vec3_t maxs, int areanum);
//returns the next reachability using the given model
int AAS_NextModelReachability(int num, int modelnum);
//returns the total area of the ground faces of the given area
float AAS_AreaGroundFaceArea(int areanum);
//returns true if the area is crouch only
int AAS_AreaCrouch(int areanum);
//returns true if a player can swim in this area
int AAS_AreaSwim(int areanum);
//returns true if the area is filled with a liquid
int AAS_AreaLiquid(int areanum);
//returns true if the area contains lava
int AAS_AreaLava(int areanum);
//returns true if the area contains slime
int AAS_AreaSlime(int areanum);
//returns true if the area has one or more ground faces
int AAS_AreaGrounded(int areanum);
//returns true if the area has one or more ladder faces
int AAS_AreaLadder(int areanum);
//returns true if the area is a jump pad
int AAS_AreaJumpPad(int areanum);
//returns true if the area is donotenter
int AAS_AreaDoNotEnter(int areanum);
