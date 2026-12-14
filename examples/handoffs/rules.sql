-- id: branch
RULE 'branch' WHEN FANOUT >= 2
  EMIT 'Multiple outgoing handoffs'
  ON TRACE PARAMETER 'name' IN 'greet' FILE 'board.js' DEPTH 4;

-- id: second-hop
RULE 'second-hop' WHEN HOP = 2 AND FANOUT >= 2
  EMIT 'Review the next handoff'
  ON TRACE PARAMETER 'name' IN 'greet' FILE 'board.js' DEPTH 4;
