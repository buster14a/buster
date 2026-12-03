typedef _Bool Mask __attribute__((ext_vector_type(4)));
typedef Mask Left, Right, (Grouped);
typedef Left DeepLeft;
typedef Right DeepRight;
typedef const Left ConstLeft;
typedef __typeof__(Left) TypeOfLeft;
typedef _Bool Unrelated __attribute__((ext_vector_type(4)));

typedef int Words __attribute__((ext_vector_type(4)));
typedef Words LeftWords, RightWords;

#ifndef VALID_ONLY
void selections(int n, Mask choose, Left left, Right right, DeepLeft deep_left, DeepRight deep_right,
                ConstLeft const_left, TypeOfLeft typeof_left, Grouped grouped, Unrelated unrelated)
{
    (void)(n && (choose ? left : right));
    (void)(n && (choose ? left : deep_left));
    (void)(n && (choose ? deep_left : left));
    (void)(n && (choose ? deep_left : deep_right));
    (void)(n && (choose ? deep_left : (choose ? deep_left : deep_right)));
    (void)(n && (choose ? deep_left : const_left));
    (void)(n && (choose ? typeof_left : left));
    (void)(n && (choose ? (Left)left : (Right)right));
    (void)(n && (choose ? grouped : right));
    (void)(n && (choose ? left : unrelated));
    (void)(n && (choose ? left : 1));
    (void)(n && (choose ? 0 : left));
}

struct pair { Left left; Right right; };

void written_arms(int n, Mask choose, struct pair pair, __typeof__(Left) first, __typeof__(Left) second)
{
    (void)(n && (choose ? (Left){0} : pair.right));
    (void)(n && (choose ? pair.left : pair.right));
    (void)(n && (choose ? first : second));
    (void)(n && (choose ? first : 0));
}

void different_element_sizes(Mask choose, LeftWords a, RightWords b, Left left, Right right)
{
    (void)((choose ? a : b) ? left : right);
}
#endif

Mask accepted(Mask choose, Left left, Right right)
{
    return choose ? (choose ? 1 : left) : right;
}
