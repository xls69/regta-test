#ifndef __GTA_BACKFACES_H__
#define __GTA_BACKFACES_H__

#ifdef FIX_BUGS

class CEntity;

void InitDrawBackfaces(void);
bool ModelDrawsBackfaces(int32 id);
bool EntityDrawsBackfaces(CEntity *e);

#endif

#endif
