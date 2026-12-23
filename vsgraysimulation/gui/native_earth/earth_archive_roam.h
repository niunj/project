#pragma once

class QString;

int roamNativeEarthArchive(const QString& planPath, unsigned frameLimit=0);
int roamSharedEarth(const QString& planPath,unsigned frameLimit);
int produceSharedEarth(const QString& planPath,int socket);
