#if (0, 1)
parenthesized
#endif
#if (1 ? (0, 1) : 0)
true_arm
#endif
#if (0 ? 0 : (0, 1))
false_arm
#endif
#if 1 ? 0, 1 : 0
unparenthesized_middle
#endif
#if (0 && 0, 1)
restored_after_and
#endif
#if 0
#elif (0, 1)
elif
#endif
