#pragma once
#include "ambones.h"
#include "amaction.h"

namespace otam {
struct ProjectModel {
  std::string name, source;
  BoneAnimation animation;
  int frames = 1;
  std::shared_ptr<const Action> muscle{};
  std::size_t muscleIndex = 0;  // Index in Project::actions when bound.
};
struct Project {
  std::vector<ProjectModel> models;
  std::vector<std::string> actions, warnings;
};

// Read embedded assets only. Never resolve project-supplied paths.
Project parseProject(std::string source, double sceneFps, int firstRow);

// One standalone skeletal Action, sampled onto scene rows. Channels use
// bits 0..2 for parent-axis XYZ translation and bit 3 for local rotation.
struct BoneAction {
  BoneAnimation animation;
  std::map<std::string, unsigned> channels;
  std::string defaultModel;
  int frames        = 1;
  bool interpolated = false;
};
BoneAction readBoneAction(std::string source, const Model &model, double fps,
                          int firstRow);
}  // namespace otam
