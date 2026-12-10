#include "reverb224xStore.h"

#include "fileManager.h"
#include "fileTransfer.h"
#include "reverb224x.h"

#include <string.h>

bool reverb224xSaveFile(const char* path)
{
    uint8_t buf[96];
    const size_t n = reverb224x::pack(buf, sizeof(buf));
    if (n == 0)
        return false;
    uint8_t status;
    do
        status = fileTransfer.saveMemoryToFile(buf, path, (uint32_t)n);
    while (status == fileTransferInProgress);
    return status == fileTransferEnd;
}

void reverb224xLoadFile(const char* path)
{
    uint8_t buf[96];
    memset(buf, 0, sizeof(buf));
    uint8_t status;
    do
        status = fileTransfer.loadFileToMemory(path, buf, sizeof(buf), fileWholeOnce);
    while (status == fileTransferInProgress);
    if (status != fileTransferEnd)
    {
        reverb224x::resetSettings();
        return;
    }
    reverb224x::unpack(buf, sizeof(buf));
}

bool reverb224xCopyFile(const char* src, const char* dest)
{
    uint8_t status;
    do
        status = fileTransfer.copyFile(src, dest);
    while (status == fileTransferInProgress);
    return status == fileTransferEnd || status == fileTransferFileNoExist;
}

void reverb224xReset()
{
    reverb224x::resetSettings();
}

void reverb224xMarkChanged()
{
    newFileManager.setProjectStructChanged();
}
