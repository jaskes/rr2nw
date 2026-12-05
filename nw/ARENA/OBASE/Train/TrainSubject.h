#pragma once

class ct_SubjectTable;

enum TrainEvent {
  train_EV_ATTACH = 0xABE1,
  train_EV_ATTACH_SMOKER = 0xABE2,
  train_EV_SETPAUSE = 0xABE3,
  train_EV_ADDCANNON = 0xABE5
};

ct_SubjectTable& TrainSubjects();
