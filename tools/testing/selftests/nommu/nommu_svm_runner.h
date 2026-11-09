/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef NOMMU_SVM_RUNNER_H
#define NOMMU_SVM_RUNNER_H

long svm_runner_spawn(const char *path);
int svm_runner_main(int argc, char **argv);

#endif /* NOMMU_SVM_RUNNER_H */
