#pragma once

#include "library/Library.h"
#include <QImage>

class QImageReader;

QSize orientedSize(QImageReader &reader);

// region 使用已校正旋转方向的原图坐标。返回图的大小不超过一个显示块。
QImage decodeTile(const Location &file, QRect region, QSize output);
