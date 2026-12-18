//training collection controls connect the tuning screen, wireless samples, and usb logger.
#ifndef SPORTS_COLLECTION_H
#define SPORTS_COLLECTION_H
#include "wireless/wire.h"
enum { COLLECTION_SAVE=10, COLLECTION_RETRY=11, COLLECTION_SKIP=12, COLLECTION_ROWS=13 };
//handle the host logger protocol, including confirmation that a reviewed sample was saved.
bool collection_command(const char *line);
void collection_adjust(int direction);
//advance the review controls or begin saving the accepted sample.
void collection_select(void);
//assemble repeated raw-sample chunks into the current capture for review and host logging.
void collection_receive(const WirePacket *packet);
void collection_result(void);
void collection_cancel(void);
unsigned collection_total(void);
#endif
