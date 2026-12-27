# CORE recording list

The 90 words of the built-in bank, in order. Record them in the bank maker page
(https://soggybag.github.io/CVSpeak/, "Add a word list" > Core), which steps
through them for you, or in one take (see ../RECORDING.md).

## Numbers

- [ ] 1. zero
- [ ] 2. one
- [ ] 3. two
- [ ] 4. three
- [ ] 5. four
- [ ] 6. five
- [ ] 7. six
- [ ] 8. seven
- [ ] 9. eight
- [ ] 10. nine
- [ ] 11. ten
- [ ] 12. eleven

## Colors

- [ ] 13. red
- [ ] 14. orange
- [ ] 15. yellow
- [ ] 16. green
- [ ] 17. blue
- [ ] 18. indigo
- [ ] 19. violet
- [ ] 20. black
- [ ] 21. white
- [ ] 22. gray
- [ ] 23. silver
- [ ] 24. gold

## Robot

- [ ] 25. error
- [ ] 26. warning
- [ ] 27. system
- [ ] 28. affirmative
- [ ] 29. negative
- [ ] 30. processing
- [ ] 31. initializing
- [ ] 32. danger
- [ ] 33. override
- [ ] 34. malfunction
- [ ] 35. computer
- [ ] 36. robot

## Synth

- [ ] 37. oscillator
- [ ] 38. filter
- [ ] 39. envelope
- [ ] 40. attack
- [ ] 41. decay
- [ ] 42. sustain
- [ ] 43. release
- [ ] 44. voltage
- [ ] 45. gate
- [ ] 46. trigger
- [ ] 47. clock
- [ ] 48. modulate

## More numbers

- [ ] 49. twelve
- [ ] 50. thirteen
- [ ] 51. fourteen
- [ ] 52. fifteen
- [ ] 53. sixteen
- [ ] 54. seventeen
- [ ] 55. eighteen
- [ ] 56. nineteen
- [ ] 57. twenty
- [ ] 58. hundred
- [ ] 59. thousand
- [ ] 60. point

## Directions and switches

- [ ] 61. yes
- [ ] 62. no
- [ ] 63. stop
- [ ] 64. go
- [ ] 65. left
- [ ] 66. right
- [ ] 67. up
- [ ] 68. down
- [ ] 69. on
- [ ] 70. off
- [ ] 71. start
- [ ] 72. minus

## Used in the phrases

- [ ] 73. liftoff
- [ ] 74. and
- [ ] 75. hello
- [ ] 76. I
- [ ] 77. am
- [ ] 78. a
- [ ] 79. can
- [ ] 80. count
- [ ] 81. to
- [ ] 82. the
- [ ] 83. quick
- [ ] 84. brown

## Used in the phrases (continued)

- [ ] 85. fox
- [ ] 86. jumps
- [ ] 87. over
- [ ] 88. lazy
- [ ] 89. dog
- [ ] 90. oh

## How to read them

- Dry room, 10-15 cm from the mic, loud but never clipping.
- Finish every consonant. No creak or breathiness at the end of a word.
- Keep a steady distance and pace, about a second between words.
- Your overall pitch doesn't matter (the module sets it), but the rise and fall
  within a word does, at INTONE above 0. Exaggerate it for more character.
- Try 12-20 words first, on the module, in two or three styles
  (flat, exaggerated, a character voice). Then pick one for all 90.

## Notes: where we left off (2026-12-26)

- BUILT-IN is CORE, still spoken by the Apple draft voice, which can't be sold.
- Waiting for: the recordings, as the .zip from the bank maker page.
- Then:
  1. Unpack the WAVs into `banks/core/` and check words.txt still matches.
  2. `make builtin` without SAY: it stops if any word is missing.
  3. Listen, `make test`, build the firmware, try it on the module.
  4. Write the short manual, and put the firmware .uf2 in a GitHub release.
- Keep the WAVs backed up: git ignores `*.wav`.
- The other eight banks use the Apple voice too and need recording before sale.
