/* Prototypes for functions defined in
update.c
 */

BOOL UpdateDisk(globaldata * );
ULONG RootSum(struct rootblock *);
void KnowExtension(struct volumedata *);
ULONG WriteRoot(ULONG blocks, globaldata *);

BOOL MakeBlockDirty(struct cachedblock * , globaldata * );
WORD FreeEmptyDBlk(struct cachedblock *, globaldata *);
WORD FreeDirBlock(struct cachedblock *, ULONG *, globaldata *);
WORD FreeDBlkOfAnode(struct cachedblock *, struct canode *, ULONG, globaldata *);


void CheckUpdate (ULONG rtbf_threshold, globaldata *);

void UpdateDatestamp (struct cachedblock *blk, globaldata *g);
