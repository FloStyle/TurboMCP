"""Run the supervised loop-cascade workflow checkpoint."""
import sys

from tidy_loop_cascade import edit_agrees, run

if __name__ == '__main__':
    if (edit_agrees('WOULD APPLY: 3 node(s) would move', 'unchanged: already tidy')
            or edit_agrees('ALREADY TIDY: no node would move', 'changed: tidied')
            or not edit_agrees('WOULD ROLL BACK: a score is worse', 'error: rolled back')):
        sys.exit('RESULT: FAIL (the preview and edit comparison is wrong)')
    sys.exit(run())
