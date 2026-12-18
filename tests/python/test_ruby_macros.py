"""Check Rails callback ownership and action filters in the native index."""

import json
import tempfile
import unittest
from pathlib import Path

from sourcequery import Index


class RubyMacroTests(unittest.TestCase):
    def test_class_callbacks_and_action_filters(self):
        source = """before_action :outside
module Admin
  class PostsController < ApplicationController
    before_action :load, :format, only: [:show, :edit]
    skip_before_action :load, :except => %i[new create]
    self.around_action(:measure, { :only => :index, :except => [] })
    before_action :dynamic, only: [:show, action]
    other.before_action :foreign
    def index
      before_action :inside
    end
  end
end
class PagesController
  around_action only: [:read] do |controller, action|
    action.call
  end
end
"""
        with tempfile.TemporaryDirectory() as directory:
            (Path(directory) / "controllers.rb").write_text(source, encoding="utf-8")
            with Index(directory) as index:
                self.assertEqual(index.query("SELECT has_errors FROM files").rows, ((0,),))
                rows = index.query(
                    "SELECT enclosing_class, macro, callback, only_actions, except_actions "
                    "FROM controller_macros ORDER BY line, id"
                ).rows

        posts = "Admin::PostsController"
        self.assertEqual(
            [(owner, macro, name, json.loads(only) if only is not None else None,
              json.loads(exclude) if exclude is not None else None)
             for owner, macro, name, only, exclude in rows],
            [
                (posts, "before_action", "load", ["show", "edit"], None),
                (posts, "before_action", "format", ["show", "edit"], None),
                (posts, "skip_before_action", "load", None, ["new", "create"]),
                (posts, "around_action", "measure", ["index"], []),
                (posts, "before_action", "dynamic", None, None),
                ("PagesController", "around_action", None, ["read"], None),
            ],
        )
