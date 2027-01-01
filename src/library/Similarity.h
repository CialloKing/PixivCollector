#pragma once

#include "Content.h"
#include "Scan.h"
#include "image/Perceptual.h"

struct SimilarPair
{
    qint64 a = 0;
    qint64 b = 0;
    int distance = 0;
};

struct SimilarityResult
{
    QList<SimilarPair> pairs;
    int unavailable = 0;
    bool limited = false;
};

SimilarityResult findSimilar(const QString &database, ScanControl &control);
void rememberPair(Database &db, const SimilarPair &pair, const QString &decision);
