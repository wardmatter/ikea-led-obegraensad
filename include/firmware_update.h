#pragma once

void firmwareUpdateBegin();
bool firmwareUpdateBusy();
const char *firmwareUpdateMessage();
void firmwareUpdatePoll();
void firmwareUpdatePrintAccess();
bool firmwareUpdateApproveAccess();
