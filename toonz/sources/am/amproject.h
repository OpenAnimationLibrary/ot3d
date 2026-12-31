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
}  // namespace otam
