// The journal of a file system (the ext3 format). Changes to the structure of the file system
// that belong together are first written to the journal and only then to their place, so after
// a power cut either all of them are there or none.
#pragma once
#include "dev.h"

struct journal {
	struct super *sb;
	struct blockdev *bdev;
	struct inode *ino;                    // the file that holds the journal
	u32 bs, first, len, seq;
	u32 *map;                             // where its blocks are on the disk
	struct list entries, hash[64];        // blocks changed since the last commit
	int count;
	struct list keep;                     // inodes that must stay in memory until then
	struct list held;                     // blocks freed since then: not to be used again yet
	u32 nheld;
	u8 uuid[16];
	void (*prepare)(struct super *sb);    // put inodes and counters into their blocks
	bool (*low)(struct super *sb);        // few free blocks left
	struct journal *next;
	int busy;                             // jcommit is at work: don't take it away
	u64 round, begun, finished;           // number of commits
	int result;                           // of the last one
	bool half;                            // which half of the journal the next one goes to
	u64 commits;
};

int journal_open(struct journal *j);          // sb, bdev, ino, bs, callbacks are set; reads the rest
void journal_close(struct journal *j);
int journal_replay(struct journal *j);        // number of blocks brought back, or an error
void jbegin(void);                            // from here to jend() nothing is committed; may be nested
void jend(void);
void jdirty(struct journal *j, struct page *p, u32 at, u32 blk);
void jkeep(struct journal *j, struct inode *i);
void jfree(struct journal *j, u32 blk);       // block no longer belongs to anything
bool jheld(struct journal *j, u32 blk);
int jcommit(struct journal *j);
