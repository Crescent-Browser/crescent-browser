// Copyright 2026 Crescent Authors. MIT License.
// For tests, never in an official build: a browser started with --crescent-page-recorder-orders=<folder> does what the file `order` in that folder says, and answers in the file `answer`. Any
// program that can start a browser could otherwise film it without a question.
//   start window|session [target id] [bare] [longest=<seconds>] | pause | resume | mark <name> | stop | cancel | restart window|session | status | list
// `bare` leaves private fields as they are, to check that the check for them works. Recordings go into <folder>/Page Recordings.
#ifndef CRESCENT_PAGE_RECORDER_ORDERS_H_
#define CRESCENT_PAGE_RECORDER_ORDERS_H_

namespace crescent {

void TakePageRecorderOrdersIfAsked();

}  // namespace crescent

#endif  // CRESCENT_PAGE_RECORDER_ORDERS_H_
