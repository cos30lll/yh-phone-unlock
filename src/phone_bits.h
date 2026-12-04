#ifndef YH_PHONE_BITS_H
#define YH_PHONE_BITS_H
#include <stdint.h>
#include <stddef.h>
#define PB_CAP 512
// 只处理固定构建已经取证的 HT 扩展 MoveData；未知分支不写入目标进程。
typedef struct {float timestamp;double location[3],accel[3];unsigned flags,mode;} PBMove;
typedef struct {unsigned char data[PB_CAP];unsigned bits,count;PBMove move[3];} PBPacket;
// target 为 NULL 时仅解码；否则重编码ClientLoc，自动扩大有符号坐标位宽。
int pb_transform(const unsigned char *src,unsigned bits,const double *target,PBPacket *out);
#endif
