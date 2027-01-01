import json
import unittest
from summarize_conversion_events import summarize


class ConversionEventsTest(unittest.TestCase):
    def test_successful_commits_have_disjoint_outcomes(self):
        def event(key, kind, reading="かな", **fields):
            return json.dumps(dict(conversion_id=key, event=kind, reading=reading, **fields))

        commit = dict(initial_proposal="仮名", final_text="仮名", explicit_edit=False,
                      edit_session_succeeded=True)
        results = summarize([
            event("a", "commit_requested", **commit),
            event("a", "commit", **commit),
            event("b", "action", action="candidate_select"),
            event("b", "commit", **dict(commit, explicit_edit=True, final_text="かな")),
            event("c", "cancel", edit_session_succeeded=True),
            event("d", "begin", previous_cancelled_id="c"),
            event("d", "commit", **commit),
            event("e", "cancel", edit_session_succeeded=True),
            event("f", "begin", "べつ", previous_cancelled_id="e"),
            event("f", "commit", "べつ", **commit),
            event("g", "commit", **dict(commit, edit_session_succeeded=False)),
            event("h", "commit", **dict(commit, initial_proposal="")),
            b"{",
        ])
        self.assertEqual(dict(results), dict(commits=4, initial_accepts=2, candidate_actions=1,
                         reselected=1, same_reading_retries=1, cancels=2, failed_edits=1, malformed=1))


if __name__ == "__main__":
    unittest.main()
