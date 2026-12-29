#pragma once

class TRasterFx;
class TXsheet;

TRasterFx *makeModelProxyFx(TXsheet *sheet, int column, double frame,
                            bool previewCamera);
