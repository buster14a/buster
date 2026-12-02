typedef unsigned Existing;
Existing first_live, *pointer_live;
_Static_assert(sizeof(first_live) == sizeof(unsigned), "a bound typedef still supplies its type");

typedef int Good[bad_bound], Dropped;
#define DROPPED_TYPE Dropped
DROPPED_TYPE value = unavailable;
DROPPED_TYPE independent_warning = 1 / 0;
int *quiet = &value;
extern float value;
float *valid_redeclaration = &value;
int independent = missing_after;

extern float previous;
Dropped previous;
float *kept_previous = &previous;

Dropped first, *second[bad_sibling_bound];
int *quiet_first = &first;
int *discarded_second = &second;

typedef __typeof__(bad_selection) Kept, UnavailableType;
UnavailableType *invalid_function(void);
int *quiet_function = &invalid_function;
int final_error = still_missing;
typedef UnavailableType RecoveredType;
RecoveredType *typed = "wrong type";

/* The visible type remains available when the discarded declarator reuses its name. */
typedef int ExistingFailure[bad_existing_bound], Existing;
Existing live_again = 1;

typedef long OtherTyp;
typedef int TypoOwner[bad_typo_bound], OtherType;
OtherType corrected_initializer = "bad";
int after_correction = missing_after_correction;
