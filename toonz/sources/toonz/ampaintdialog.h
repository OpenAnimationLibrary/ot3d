#pragma once

class QWidget;
class TXshAMLevel;
namespace otam {
struct Document;
struct Mesh;
}  // namespace otam

void openAMPaintDialog(QWidget *parent, TXshAMLevel *level);

// Inspect the model and a proposed or saved layout. Zero means no change.
int chooseAMPaintSurface(QWidget *parent, const otam::Document &document,
                         const otam::Mesh &mesh, int savedResolution);
